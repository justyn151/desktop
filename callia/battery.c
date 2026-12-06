#define _GNU_SOURCE
#include "callia.h"

#include <dirent.h>
#include <math.h>
#include <linux/netlink.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <lauxlib.h>
#include <lua.h>

/* The battery and brightness services: charge and state from
   /sys/class/power_supply, read again when the kernel says a power supply
   changed (a uevent: plugging in is seen at once) and every 30 s, as a
   battery's charge doesn't send one on every percent; and the backlight
   from /sys/class/backlight, read again on its uevent, which the kernel
   sends whenever brightness is written (logind's SetBrightness, as dwl's
   keys use, writes it). brightness.set and .change write it the same way. */

#define BATTERY_SECONDS 30.0

struct power {
    bool present;    /* There's a battery. */
    int percent;     /* 0 to 100. */
    char status[32]; /* "Charging", "Discharging", "Full", "Not charging". */
    bool plugged;    /* On AC. */
    double seconds;  /* Until empty while discharging, until full while charging; < 0 unknown. */
};

struct backlight {
    bool present;
    int percent; /* 0 to 100. */
    long value, max; /* Raw, as the driver counts. */
    char name[256];
};

static struct {
    int uevent; /* NETLINK_KOBJECT_UEVENT, or -1. */
    double next;
    struct power now;
    struct backlight light;
} battery = {.uevent = -1};

static bool read_line(const char *directory, const char *file, char *out, size_t size)
{
    char path[512];
    snprintf(path, sizeof path, "/sys/class/power_supply/%s/%s", directory, file);
    FILE *stream = fopen(path, "r");
    if (!stream)
        return false;
    bool got = fgets(out, (int)size, stream) != NULL;
    fclose(stream);
    if (got)
        out[strcspn(out, "\n")] = 0;
    return got;
}

static long read_number(const char *directory, const char *file)
{
    char text[64];
    return read_line(directory, file, text, sizeof text) ? strtol(text, NULL, 10) : -1;
}

/* Every battery summed; any online mains or USB supply is AC. */
static struct power read_power(void)
{
    struct power power = {.seconds = -1};
    DIR *dir = opendir("/sys/class/power_supply");
    if (!dir)
        return power;
    long now = 0, full = 0, rate = 0;
    int capacity_sum = 0, batteries = 0;
    bool energy = true;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] == '.')
            continue;
        char type[32];
        if (!read_line(entry->d_name, "type", type, sizeof type))
            continue;
        if (strcmp(type, "Mains") == 0 || strcmp(type, "USB") == 0) {
            power.plugged |= read_number(entry->d_name, "online") == 1;
            continue;
        }
        if (strcmp(type, "Battery") != 0 || read_number(entry->d_name, "present") == 0)
            continue;
        char scope[32];
        if (read_line(entry->d_name, "scope", scope, sizeof scope) && strcmp(scope, "Device") == 0)
            continue; /* A mouse's or a headset's, not the laptop's. */
        batteries++;
        long capacity = read_number(entry->d_name, "capacity");
        capacity_sum += capacity > 0 ? (int)capacity : 0;
        long e_now = read_number(entry->d_name, "energy_now"), e_full = read_number(entry->d_name, "energy_full");
        long p_now = read_number(entry->d_name, "power_now");
        if (e_now < 0) {
            energy = false;
            e_now = read_number(entry->d_name, "charge_now");
            e_full = read_number(entry->d_name, "charge_full");
            p_now = read_number(entry->d_name, "current_now");
        }
        if (e_now >= 0 && e_full > 0) {
            now += e_now;
            full += e_full;
            rate += p_now > 0 ? p_now : 0;
        }
        if (batteries == 1)
            read_line(entry->d_name, "status", power.status, sizeof power.status);
    }
    closedir(dir);
    (void)energy;
    if (batteries == 0)
        return power;
    power.present = true;
    power.percent = full > 0 ? (int)((now * 100 + full / 2) / full) : capacity_sum / batteries;
    if (power.percent > 100)
        power.percent = 100;
    if (rate > 0 && strcmp(power.status, "Discharging") == 0)
        power.seconds = (double)now / (double)rate * 3600;
    else if (rate > 0 && strcmp(power.status, "Charging") == 0)
        power.seconds = (double)(full - now) / (double)rate * 3600;
    return power;
}

/* The first backlight, as dwl's keys pick it. */
static struct backlight read_backlight(void)
{
    struct backlight light = {0};
    DIR *dir = opendir("/sys/class/backlight");
    if (!dir)
        return light;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] != '.') {
            snprintf(light.name, sizeof light.name, "%s", entry->d_name);
            break;
        }
    }
    closedir(dir);
    if (!light.name[0])
        return light;
    char path[320], text[32];
    long value[2] = {-1, -1};
    const char *files[] = {"brightness", "max_brightness"};
    for (int i = 0; i < 2; ++i) {
        snprintf(path, sizeof path, "/sys/class/backlight/%s/%s", light.name, files[i]);
        FILE *stream = fopen(path, "r");
        if (stream && fgets(text, sizeof text, stream))
            value[i] = strtol(text, NULL, 10);
        if (stream)
            fclose(stream);
    }
    if (value[0] < 0 || value[1] <= 0)
        return light;
    light.present = true;
    light.value = value[0];
    light.max = value[1];
    light.percent = (int)((value[0] * 100 + value[1] / 2) / value[1]);
    return light;
}

static void refresh_backlight(void)
{
    struct backlight light = read_backlight();
    bool changed = light.present != battery.light.present || light.percent != battery.light.percent;
    battery.light = light;
    if (changed)
        services_changed(WATCH_BRIGHTNESS);
}

static void refresh(double now)
{
    struct power power = read_power();
    battery.next = now + BATTERY_SECONDS;
    /* The time left wobbles with the load: a change in it alone doesn't
       build again, except by the minute. */
    bool changed = power.present != battery.now.present || power.percent != battery.now.percent ||
                   power.plugged != battery.now.plugged || strcmp(power.status, battery.now.status) != 0 ||
                   (long)(power.seconds / 60) != (long)(battery.now.seconds / 60);
    battery.now = power;
    if (changed)
        services_changed(WATCH_BATTERY);
}

void battery_start(void)
{
    battery.uevent = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (battery.uevent >= 0) {
        struct sockaddr_nl address = {.nl_family = AF_NETLINK, .nl_groups = 1};
        if (bind(battery.uevent, (struct sockaddr *)&address, sizeof address) < 0) {
            close(battery.uevent);
            battery.uevent = -1;
        }
    }
    battery.now = read_power();
    battery.light = read_backlight();
    battery.next = now_seconds() + BATTERY_SECONDS;
}

void battery_stop(void)
{
    if (battery.uevent >= 0)
        close(battery.uevent);
    battery.uevent = -1;
}

int battery_fd(void)
{
    return battery.uevent;
}

double battery_deadline(void)
{
    return battery.now.present ? battery.next : -1;
}

/* A uevent arrived, or the time came. */
void battery_dispatch(bool readable, double now)
{
    bool power_supply = false, backlight = false;
    while (readable) {
        char buffer[4096];
        ssize_t length = recv(battery.uevent, buffer, sizeof buffer - 1, 0);
        if (length <= 0)
            break;
        buffer[length] = 0;
        /* "change@/devices/.../power_supply/BAT0" then KEY=value strings. */
        for (char *p = buffer; p < buffer + length; p += strlen(p) + 1) {
            if (strcmp(p, "SUBSYSTEM=power_supply") == 0)
                power_supply = true;
            else if (strcmp(p, "SUBSYSTEM=backlight") == 0)
                backlight = true;
        }
    }
    if (power_supply || now >= battery.next)
        refresh(now);
    if (backlight)
        refresh_backlight();
}

/* Lua: battery.present, .percent, .status, .charging, .plugged, .seconds */
static int battery_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_BATTERY);
    const struct power *power = &battery.now;
    if (strcmp(key, "present") == 0)
        lua_pushboolean(L, power->present);
    else if (!power->present)
        lua_pushnil(L);
    else if (strcmp(key, "percent") == 0)
        lua_pushinteger(L, power->percent);
    else if (strcmp(key, "status") == 0)
        lua_pushstring(L, power->status);
    else if (strcmp(key, "charging") == 0)
        lua_pushboolean(L, strcmp(power->status, "Charging") == 0);
    else if (strcmp(key, "plugged") == 0)
        lua_pushboolean(L, power->plugged);
    else if (strcmp(key, "seconds") == 0 && power->seconds >= 0)
        lua_pushinteger(L, (lua_Integer)power->seconds);
    else if (strcmp(key, "seconds") == 0)
        lua_pushnil(L);
    else
        return luaL_error(L, "battery has present, percent, status, charging, plugged and seconds, not %s", key);
    return 1;
}

/* Ask logind for a raw level, never dark, and show it at once: a scroll's
   next step goes on from here rather than from a level the kernel hasn't
   reported yet. Its uevent corrects it. */
static void set_backlight(long value)
{
    struct backlight *light = &battery.light;
    long floor = light->max / 100 > 1 ? light->max / 100 : 1;
    value = value < floor ? floor : value > light->max ? light->max : value;
    if (value == light->value || !status_set_brightness(light->name, (uint32_t)value))
        return;
    light->value = value;
    int percent = (int)((value * 100 + light->max / 2) / light->max);
    if (percent != light->percent) {
        light->percent = percent;
        services_changed(WATCH_BRIGHTNESS);
    }
}

/* brightness.set(p): to p percent, 1 at the least. */
static int brightness_set(lua_State *L)
{
    script_no_binding(L, "brightness.set()");
    double percent = luaL_checknumber(L, 1);
    if (battery.light.present)
        set_backlight(lround(percent * (double)battery.light.max / 100));
    return 0;
}

/* brightness.change(d): up or down by d percent, as dwl's keys step:
   below 10% a percent at a time, so the low end stays usable. */
static int brightness_change(lua_State *L)
{
    script_no_binding(L, "brightness.change()");
    double delta = luaL_checknumber(L, 1);
    const struct backlight *light = &battery.light;
    if (!light->present || delta == 0)
        return 0;
    bool low = delta > 0 ? light->value * 100 < light->max * 10 : light->value * 100 <= light->max * 10;
    long step = low ? light->max / 100 : lround(fabs(delta) * (double)light->max / 100);
    if (step < 1)
        step = 1;
    set_backlight(light->value + (delta > 0 ? step : -step));
    return 0;
}

/* Lua: brightness.present, .percent, .set(p), .change(d). */
static int brightness_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    if (strcmp(key, "set") == 0 || strcmp(key, "change") == 0) {
        lua_pushcfunction(L, key[0] == 's' ? brightness_set : brightness_change);
        return 1;
    }
    script_reads(L, WATCH_BRIGHTNESS);
    if (strcmp(key, "present") == 0)
        lua_pushboolean(L, battery.light.present);
    else if (strcmp(key, "percent") == 0 && battery.light.present)
        lua_pushinteger(L, battery.light.percent);
    else if (strcmp(key, "percent") == 0)
        lua_pushnil(L);
    else
        return luaL_error(L, "brightness has present, percent, set and change, not %s", key);
    return 1;
}

static void service_table(lua_State *L, lua_CFunction index, const char *name)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_pushcfunction(L, index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, name);
}

void battery_lua(lua_State *L)
{
    service_table(L, battery_index, "battery");
    service_table(L, brightness_index, "brightness");
}
