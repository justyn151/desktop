#define _GNU_SOURCE
#include "caliv.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <lauxlib.h>
#include <lua.h>
#include <pulse/pulseaudio.h>

/* The audio service: the default output's and input's volume and mute,
   from PipeWire's (or PulseAudio's) libpulse server. libpulse runs on its
   own thread; changes wake caliv's loop through an eventfd. Its callbacks
   run with the mainloop's lock held, and the main thread takes it to read
   or to send. */

struct device {
    bool present;
    double volume; /* Average of the channels, 1 = 100%. */
    bool muted;
    char name[256];        /* The server's name for it. */
    char description[256]; /* What it's called. */
    pa_cvolume channels;
    /* What caliv last asked for, until the server says so too (or 0.5 s
       pass): replies to earlier changes, arriving while the wheel still
       turns, mustn't take the level back. */
    double target, target_until;
    bool target_muted;
    double muted_until;
};

static struct {
    pa_threaded_mainloop *loop;
    pa_context *context;
    int wake; /* eventfd: something changed. */
    bool connected;
    char sink_name[256], source_name[256]; /* The defaults. */
    struct device output, input;
} pulse = {.wake = -1};

static void wake(void)
{
    uint64_t one = 1;
    if (write(pulse.wake, &one, sizeof one) < 0) {
        /* Already pending: the loop will read it. */
    }
}

static void read_device(struct device *device, const char *name, const char *description, const pa_cvolume *volume,
                        int mute)
{
    double now = now_seconds();
    bool same = strcmp(device->name, name ? name : "") == 0;
    double level = (double)pa_cvolume_avg(volume) / PA_VOLUME_NORM;
    device->present = true;
    snprintf(device->name, sizeof device->name, "%s", name ? name : "");
    snprintf(device->description, sizeof device->description, "%s", description ? description : "");
    if (!same || now >= device->target_until || fabs(level - device->target) < 0.006) {
        device->channels = *volume;
        device->volume = level;
        device->target_until = 0;
    }
    if (!same || now >= device->muted_until || (mute != 0) == device->target_muted) {
        device->muted = mute != 0;
        device->muted_until = 0;
    }
}

static void got_sink(pa_context *context, const pa_sink_info *info, int eol, void *data)
{
    (void)context, (void)data;
    if (eol || !info)
        return;
    read_device(&pulse.output, info->name, info->description, &info->volume, info->mute);
    wake();
}

static void got_source(pa_context *context, const pa_source_info *info, int eol, void *data)
{
    (void)context, (void)data;
    if (eol || !info)
        return;
    read_device(&pulse.input, info->name, info->description, &info->volume, info->mute);
    wake();
}

static void forget(pa_operation *operation)
{
    if (operation)
        pa_operation_unref(operation);
}

static void got_server(pa_context *context, const pa_server_info *info, void *data)
{
    (void)data;
    if (!info)
        return;
    snprintf(pulse.sink_name, sizeof pulse.sink_name, "%s", info->default_sink_name ? info->default_sink_name : "");
    snprintf(pulse.source_name, sizeof pulse.source_name, "%s",
             info->default_source_name ? info->default_source_name : "");
    if (!pulse.sink_name[0])
        pulse.output.present = false;
    if (!pulse.source_name[0])
        pulse.input.present = false;
    if (pulse.sink_name[0])
        forget(pa_context_get_sink_info_by_name(context, pulse.sink_name, got_sink, NULL));
    if (pulse.source_name[0])
        forget(pa_context_get_source_info_by_name(context, pulse.source_name, got_source, NULL));
    wake();
}

static void changed(pa_context *context, pa_subscription_event_type_t type, uint32_t index, void *data)
{
    (void)index, (void)data;
    pa_subscription_event_type_t facility = type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    if (facility == PA_SUBSCRIPTION_EVENT_SERVER || facility == PA_SUBSCRIPTION_EVENT_SINK ||
        facility == PA_SUBSCRIPTION_EVENT_SOURCE)
        forget(pa_context_get_server_info(context, got_server, NULL));
}

static void connect_server(void);

static void retry(pa_mainloop_api *api, pa_time_event *event, const struct timeval *when, void *data)
{
    (void)when, (void)data;
    api->time_free(event);
    connect_server();
}

static void state_changed(pa_context *context, void *data)
{
    (void)data;
    switch (pa_context_get_state(context)) {
    case PA_CONTEXT_READY:
        pulse.connected = true;
        pa_context_set_subscribe_callback(context, changed, NULL);
        forget(pa_context_subscribe(context,
                                    PA_SUBSCRIPTION_MASK_SERVER | PA_SUBSCRIPTION_MASK_SINK |
                                        PA_SUBSCRIPTION_MASK_SOURCE,
                                    NULL, NULL));
        forget(pa_context_get_server_info(context, got_server, NULL));
        break;
    case PA_CONTEXT_FAILED:
    case PA_CONTEXT_TERMINATED: {
        /* The server went away (or isn't up yet): try again in 2 s. */
        pulse.connected = false;
        pulse.output.present = pulse.input.present = false;
        wake();
        pa_context_unref(pulse.context);
        pulse.context = NULL;
        pa_mainloop_api *api = pa_threaded_mainloop_get_api(pulse.loop);
        struct timeval when;
        pa_timeval_add(pa_gettimeofday(&when), 2 * PA_USEC_PER_SEC);
        api->time_new(api, &when, retry, NULL);
        break;
    }
    default:
        break;
    }
}

static void connect_server(void)
{
    pa_proplist *properties = pa_proplist_new();
    pa_proplist_sets(properties, PA_PROP_APPLICATION_NAME, "caliv");
    pa_proplist_sets(properties, PA_PROP_APPLICATION_ID, "caliv");
    pulse.context = pa_context_new_with_proplist(pa_threaded_mainloop_get_api(pulse.loop), "caliv", properties);
    pa_proplist_free(properties);
    if (!pulse.context)
        return;
    pa_context_set_state_callback(pulse.context, state_changed, NULL);
    if (pa_context_connect(pulse.context, NULL, PA_CONTEXT_NOFAIL, NULL) < 0)
        state_changed(pulse.context, NULL);
}

bool audio_start(void)
{
    pulse.wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    pulse.loop = pa_threaded_mainloop_new();
    if (pulse.wake < 0 || !pulse.loop)
        return false;
    pa_threaded_mainloop_lock(pulse.loop);
    connect_server();
    pa_threaded_mainloop_unlock(pulse.loop);
    if (pa_threaded_mainloop_start(pulse.loop) < 0)
        return false;
    return true;
}

void audio_stop(void)
{
    if (pulse.loop) {
        pa_threaded_mainloop_stop(pulse.loop);
        if (pulse.context) {
            pa_context_set_state_callback(pulse.context, NULL, NULL); /* Disconnecting mustn't free it under us. */
            pa_context_disconnect(pulse.context);
            pa_context_unref(pulse.context);
        }
        pa_threaded_mainloop_free(pulse.loop);
    }
    if (pulse.wake >= 0)
        close(pulse.wake);
    pulse.loop = NULL;
    pulse.context = NULL;
    pulse.wake = -1;
}

int audio_fd(void)
{
    return pulse.wake;
}

void audio_dispatch(void)
{
    uint64_t count;
    if (read(pulse.wake, &count, sizeof count) == sizeof count)
        services_changed(WATCH_AUDIO);
}

/* Lua: audio.output and audio.input read live; the functions change them. */

static int device_index(lua_State *L)
{
    bool input = lua_toboolean(L, lua_upvalueindex(1));
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_AUDIO);
    if (!pulse.loop) {
        lua_pushnil(L);
        return 1;
    }
    pa_threaded_mainloop_lock(pulse.loop);
    struct device device = input ? pulse.input : pulse.output;
    pa_threaded_mainloop_unlock(pulse.loop);
    if (strcmp(key, "present") == 0)
        lua_pushboolean(L, device.present);
    else if (!device.present)
        lua_pushnil(L);
    else if (strcmp(key, "volume") == 0)
        lua_pushnumber(L, round(device.volume * 1000) / 1000);
    else if (strcmp(key, "muted") == 0)
        lua_pushboolean(L, device.muted);
    else if (strcmp(key, "name") == 0)
        lua_pushstring(L, device.description);
    else
        return luaL_error(L, "audio.%s has present, volume, muted and name, not %s", input ? "input" : "output",
                          key);
    return 1;
}

static void set_volume(bool input, double volume)
{
    if (!pulse.loop)
        return;
    volume = volume < 0 ? 0 : volume > 1.5 ? 1.5 : volume;
    pa_threaded_mainloop_lock(pulse.loop);
    struct device *device = input ? &pulse.input : &pulse.output;
    if (pulse.connected && device->present) {
        pa_cvolume channels = device->channels;
        pa_cvolume_scale(&channels, (pa_volume_t)lround(volume * PA_VOLUME_NORM));
        if (input)
            forget(pa_context_set_source_volume_by_name(pulse.context, device->name, &channels, NULL, NULL));
        else
            forget(pa_context_set_sink_volume_by_name(pulse.context, device->name, &channels, NULL, NULL));
        device->channels = channels;
        device->volume = volume;
        device->target = volume;
        device->target_until = now_seconds() + 0.5;
    }
    pa_threaded_mainloop_unlock(pulse.loop);
}

static void set_muted(bool input, int muted) /* -1 toggles. */
{
    if (!pulse.loop)
        return;
    pa_threaded_mainloop_lock(pulse.loop);
    struct device *device = input ? &pulse.input : &pulse.output;
    if (pulse.connected && device->present) {
        bool value = muted < 0 ? !device->muted : muted != 0;
        if (input)
            forget(pa_context_set_source_mute_by_name(pulse.context, device->name, value, NULL, NULL));
        else
            forget(pa_context_set_sink_mute_by_name(pulse.context, device->name, value, NULL, NULL));
        device->muted = value;
        device->target_muted = value;
        device->muted_until = now_seconds() + 0.5;
    }
    pa_threaded_mainloop_unlock(pulse.loop);
}

static double current_volume(bool input)
{
    if (!pulse.loop)
        return 0;
    pa_threaded_mainloop_lock(pulse.loop);
    double volume = input ? pulse.input.volume : pulse.output.volume;
    pa_threaded_mainloop_unlock(pulse.loop);
    return volume;
}

/* audio.set_volume(v) and audio.set_input_volume(v): 1 is 100%, up to 1.5. */
static int audio_set_volume(lua_State *L)
{
    bool input = lua_toboolean(L, lua_upvalueindex(1));
    script_no_binding(L, input ? "audio.set_input_volume()" : "audio.set_volume()");
    set_volume(input, luaL_checknumber(L, 1));
    return 0;
}

/* audio.change_volume(d): up or down by d (0.05 is 5%), from 0 to 1. A
   level above 1 (set elsewhere) only goes down. */
static int audio_change_volume(lua_State *L)
{
    bool input = lua_toboolean(L, lua_upvalueindex(1));
    script_no_binding(L, input ? "audio.change_input_volume()" : "audio.change_volume()");
    double delta = luaL_checknumber(L, 1), volume = current_volume(input);
    double target = volume + delta;
    if (delta > 0 && target > 1)
        target = volume > 1 ? volume : 1;
    set_volume(input, round(target * 100) / 100);
    return 0;
}

/* audio.set_muted(b), audio.toggle_muted(), and the same for the input. */
static int audio_set_muted(lua_State *L)
{
    bool input = lua_toboolean(L, lua_upvalueindex(1));
    script_no_binding(L, "audio.set_muted()");
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    set_muted(input, lua_toboolean(L, 1));
    return 0;
}

static int audio_toggle_muted(lua_State *L)
{
    bool input = lua_toboolean(L, lua_upvalueindex(1));
    script_no_binding(L, "audio.toggle_muted()");
    set_muted(input, -1);
    return 0;
}

static void closure(lua_State *L, const char *name, lua_CFunction function, bool input)
{
    lua_pushboolean(L, input);
    lua_pushcclosure(L, function, 1);
    lua_setfield(L, -2, name);
}

static void device_table(lua_State *L, const char *name, bool input)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_pushboolean(L, input);
    lua_pushcclosure(L, device_index, 1);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, name);
}

void audio_lua(lua_State *L)
{
    lua_newtable(L);
    device_table(L, "output", false);
    device_table(L, "input", true);
    closure(L, "set_volume", audio_set_volume, false);
    closure(L, "set_input_volume", audio_set_volume, true);
    closure(L, "change_volume", audio_change_volume, false);
    closure(L, "change_input_volume", audio_change_volume, true);
    closure(L, "set_muted", audio_set_muted, false);
    closure(L, "set_input_muted", audio_set_muted, true);
    closure(L, "toggle_muted", audio_toggle_muted, false);
    closure(L, "toggle_input_muted", audio_toggle_muted, true);
    lua_setglobal(L, "audio");
}
