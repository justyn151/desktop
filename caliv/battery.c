#define _GNU_SOURCE
#include "caliv.h"

#include <dirent.h>
#include <linux/netlink.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <lauxlib.h>
#include <lua.h>

/* The battery service: charge and state from /sys/class/power_supply, read
   again when the kernel says a power supply changed (a uevent: plugging in
   is seen at once) and every 30 s, as a battery's charge doesn't send
   one on every percent. */

#define BATTERY_SECONDS 30.0

struct power {
    bool present;    /* There's a battery. */
    int percent;     /* 0 to 100. */
    char status[32]; /* "Charging", "Discharging", "Full", "Not charging". */
    bool plugged;    /* On AC. */
    double seconds;  /* Until empty while discharging, until full while charging; < 0 unknown. */
};

static struct {
    int uevent; /* NETLINK_KOBJECT_UEVENT, or -1. */
    double next;
    struct power now;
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
    bool power_supply = false;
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
        }
    }
    if (power_supply || now >= battery.next)
        refresh(now);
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

void battery_lua(lua_State *L)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_pushcfunction(L, battery_index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "battery");
}
