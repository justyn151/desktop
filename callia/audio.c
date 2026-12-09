#define _GNU_SOURCE
#include "callia.h"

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
   own thread; changes wake callia's loop through an eventfd. Its callbacks
   run with the mainloop's lock held, and the main thread takes it to read
   or to send. */

struct device {
    bool present;
    double volume; /* Average of the channels, 1 = 100%. */
    bool muted;
    char name[256];        /* The server's name for it. */
    char description[256]; /* What it's called. */
    pa_cvolume channels;
    /* What callia last asked for, until the server says so too (or 0.5 s
       pass): replies to earlier changes, arriving while the wheel still
       turns, mustn't take the level back. */
    double target, target_until;
    bool target_muted;
    double muted_until;
};

/* The mixer's view: every output, input, stream and card. */
enum node_type { NODE_OUTPUT, NODE_INPUT_DEVICE, NODE_STREAM };

struct node {
    uint32_t index;
    char name[256];        /* Devices: the server's name, what set-default takes. */
    char label[160];       /* The description, or the application's name. */
    char detail[160];      /* Streams: what's playing. */
    char icon[96];         /* Streams: the application's icon name. */
    char kind[16];         /* Devices: speaker, headphones, headset, hdmi, bluetooth, usb, microphone. */
    pa_cvolume volume;
    bool muted, has_volume, corked, running;
    uint32_t sink;         /* Streams: where they play. */
    uint32_t monitor;      /* Outputs: their monitor source, for the meter. */
    bool is_monitor;       /* Inputs: an output's monitor. */
    uint32_t card;
    /* As in struct device: what callia asked for, until the server agrees. */
    double target, target_until;
    bool target_muted;
    double muted_until;
};

struct nodes {
    struct node *items;
    size_t count;
    /* Being listed: replaces items when the list ends. */
    struct node *next;
    size_t next_count;
    bool listing;
};

struct profile {
    char name[128], label[160];
    bool available;
};

struct card {
    uint32_t index;
    char label[160], active[128];
    struct profile *profiles;
    size_t profile_count;
};

struct cards {
    struct card *items, *next;
    size_t count, next_count;
};

/* A peak-detecting record stream on a source: an output's monitor or a mic. */
struct meter {
    uint32_t source;
    pa_stream *stream;
    float peak;
    double at, wanted; /* The last peak; the last time a binding read it. */
};

#define MAX_METERS 32

static struct {
    pa_threaded_mainloop *loop;
    pa_context *context;
    int wake; /* eventfd: something changed. */
    bool connected;
    char sink_name[256], source_name[256]; /* The defaults. */
    struct device output, input;
    struct nodes sinks, sources, streams, recorders; /* recorders: apps taking sound in (source outputs). */
    struct cards cards;
    struct meter *meters[MAX_METERS]; /* Each its own allocation: streams hold a pointer. */
    size_t meter_count;
    bool meter_moved; /* A peak changed since the loop last looked. */
    bool dirty;       /* Anything else did. */
} pulse = {.wake = -1};

static void poke(void)
{
    uint64_t one = 1;
    if (write(pulse.wake, &one, sizeof one) < 0) {
        /* Already pending. */
    }
}

/* Something other than a meter changed. */
static void wake(void)
{
    pulse.dirty = true;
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

static void list_all(pa_context *context, unsigned which);

static void changed(pa_context *context, pa_subscription_event_type_t type, uint32_t index, void *data)
{
    (void)index, (void)data;
    pa_subscription_event_type_t facility = type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    if (facility == PA_SUBSCRIPTION_EVENT_SERVER || facility == PA_SUBSCRIPTION_EVENT_SINK ||
        facility == PA_SUBSCRIPTION_EVENT_SOURCE)
        forget(pa_context_get_server_info(context, got_server, NULL));
    list_all(context, facility == PA_SUBSCRIPTION_EVENT_SINK ? 1 : facility == PA_SUBSCRIPTION_EVENT_SOURCE ? 2 :
                      facility == PA_SUBSCRIPTION_EVENT_SINK_INPUT ? 4 : facility == PA_SUBSCRIPTION_EVENT_CARD ? 8 :
                      facility == PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT ? 16 :
                      facility == PA_SUBSCRIPTION_EVENT_SERVER ? 3 : 0);
}


/* The mixer's lists: each is listed again whole when its facility changes,
   into next, and replaces items when the list ends. A level callia just set
   stays until the server agrees, as for the defaults. */

static struct node *find_node(struct node *items, size_t count, uint32_t index)
{
    for (size_t i = 0; i < count; ++i) {
        if (items[i].index == index)
            return &items[i];
    }
    return NULL;
}

static struct node *list_add(struct nodes *nodes)
{
    struct node *grown = realloc(nodes->next, (nodes->next_count + 1) * sizeof *grown);
    if (!grown)
        return NULL;
    nodes->next = grown;
    struct node *node = &grown[nodes->next_count++];
    *node = (struct node){.monitor = PA_INVALID_INDEX, .sink = PA_INVALID_INDEX, .card = PA_INVALID_INDEX};
    return node;
}

/* Carry what callia asked for over from the old list. */
static void keep_targets(struct nodes *nodes, struct node *node)
{
    struct node *old = find_node(nodes->items, nodes->count, node->index);
    if (!old)
        return;
    double now = now_seconds();
    double level = (double)pa_cvolume_avg(&node->volume) / PA_VOLUME_NORM;
    if (now < old->target_until && fabs(level - old->target) >= 0.006) {
        node->volume = old->volume;
        node->target = old->target, node->target_until = old->target_until;
    }
    if (now < old->muted_until && node->muted != old->target_muted) {
        node->muted = old->muted;
        node->target_muted = old->target_muted, node->muted_until = old->muted_until;
    }
}

static void list_end(struct nodes *nodes)
{
    free(nodes->items);
    nodes->items = nodes->next;
    nodes->count = nodes->next_count;
    nodes->next = NULL;
    nodes->next_count = 0;
    nodes->listing = false;
    wake();
}

static void list_fail(struct nodes *nodes)
{
    free(nodes->next);
    nodes->next = NULL;
    nodes->next_count = 0;
    nodes->listing = false;
}

static bool has(const char *text, const char *part)
{
    return text && strcasestr(text, part);
}

/* What a device is, for its icon. */
static void device_kind(char *kind, size_t size, pa_proplist *properties, const char *port, bool input)
{
    const char *bus = pa_proplist_gets(properties, PA_PROP_DEVICE_BUS);
    const char *form = pa_proplist_gets(properties, PA_PROP_DEVICE_FORM_FACTOR);
    const char *what = input ? "microphone" : "speaker";
    if (has(bus, "bluetooth"))
        what = "bluetooth";
    else if (has(port, "hdmi") || has(port, "displayport") || has(port, "iec958"))
        what = "hdmi";
    else if (has(form, "headset") || has(port, "headset"))
        what = "headset";
    else if (has(form, "headphone") || has(port, "headphone"))
        what = "headphones";
    else if (has(bus, "usb"))
        what = "usb";
    snprintf(kind, size, "%s", what);
}

static void copy(char *to, size_t size, const char *from)
{
    snprintf(to, size, "%s", from ? from : "");
}

static void listed_sink(pa_context *context, const pa_sink_info *info, int eol, void *data)
{
    (void)context, (void)data;
    if (eol < 0)
        { list_fail(&pulse.sinks); return; }
    if (eol)
        { list_end(&pulse.sinks); return; }
    struct node *node = list_add(&pulse.sinks);
    if (!node)
        return;
    node->index = info->index;
    copy(node->name, sizeof node->name, info->name);
    copy(node->label, sizeof node->label, info->description);
    device_kind(node->kind, sizeof node->kind, info->proplist, info->active_port ? info->active_port->name : NULL,
                false);
    node->volume = info->volume;
    node->muted = info->mute;
    node->has_volume = true;
    node->running = info->state == PA_SINK_RUNNING;
    node->monitor = info->monitor_source;
    node->card = info->card;
    keep_targets(&pulse.sinks, node);
}

static void listed_source(pa_context *context, const pa_source_info *info, int eol, void *data)
{
    (void)context, (void)data;
    if (eol < 0)
        { list_fail(&pulse.sources); return; }
    if (eol)
        { list_end(&pulse.sources); return; }
    struct node *node = list_add(&pulse.sources);
    if (!node)
        return;
    node->index = info->index;
    copy(node->name, sizeof node->name, info->name);
    copy(node->label, sizeof node->label, info->description);
    device_kind(node->kind, sizeof node->kind, info->proplist, info->active_port ? info->active_port->name : NULL,
                true);
    node->volume = info->volume;
    node->muted = info->mute;
    node->has_volume = true;
    node->running = info->state == PA_SOURCE_RUNNING;
    node->is_monitor = info->monitor_of_sink != PA_INVALID_INDEX;
    node->card = info->card;
    keep_targets(&pulse.sources, node);
}

static void listed_stream(pa_context *context, const pa_sink_input_info *info, int eol, void *data)
{
    (void)context, (void)data;
    if (eol < 0)
        { list_fail(&pulse.streams); return; }
    if (eol)
        { list_end(&pulse.streams); return; }
    struct node *node = list_add(&pulse.streams);
    if (!node)
        return;
    const char *app = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME);
    const char *media = pa_proplist_gets(info->proplist, PA_PROP_MEDIA_NAME);
    const char *icon = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_ICON_NAME);
    const char *binary = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_BINARY);
    node->index = info->index;
    copy(node->label, sizeof node->label, app && *app ? app : binary && *binary ? binary : info->name);
    copy(node->detail, sizeof node->detail, media && *media ? media : info->name);
    copy(node->icon, sizeof node->icon, icon && *icon ? icon : binary);
    node->volume = info->volume;
    node->muted = info->mute;
    node->has_volume = info->has_volume && info->volume_writable;
    node->corked = info->corked;
    node->sink = info->sink;
    keep_targets(&pulse.streams, node);
}

/* What records: the source outputs, but not callia's own meters, nor a
   monitor's (an app showing levels, or taking the desktop's sound). */
static void listed_recorder(pa_context *context, const pa_source_output_info *info, int eol, void *data)
{
    (void)context, (void)data;
    if (eol < 0)
        { list_fail(&pulse.recorders); return; }
    if (eol)
        { list_end(&pulse.recorders); return; }
    const char *pid = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_ID);
    if (pid && atol(pid) == (long)getpid())
        return;
    if (info->resample_method && strcmp(info->resample_method, "peaks") == 0)
        return;
    const char *app = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME);
    const char *icon = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_ICON_NAME);
    const char *binary = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_BINARY);
    struct node *node = list_add(&pulse.recorders);
    if (!node)
        return;
    node->index = info->index;
    copy(node->label, sizeof node->label, app && *app ? app : binary && *binary ? binary : info->name);
    copy(node->icon, sizeof node->icon, icon && *icon ? icon : binary);
    node->corked = info->corked;
    node->sink = info->source; /* The source it takes from. */
}

static void free_cards(struct card *cards, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        free(cards[i].profiles);
    free(cards);
}

static void listed_card(pa_context *context, const pa_card_info *info, int eol, void *data)
{
    (void)context, (void)data;
    if (eol) {
        if (eol > 0) {
            free_cards(pulse.cards.items, pulse.cards.count);
            pulse.cards.items = pulse.cards.next;
            pulse.cards.count = pulse.cards.next_count;
            wake();
        } else {
            free_cards(pulse.cards.next, pulse.cards.next_count);
        }
        pulse.cards.next = NULL;
        pulse.cards.next_count = 0;
        return;
    }
    struct card *grown = realloc(pulse.cards.next, (pulse.cards.next_count + 1) * sizeof *grown);
    if (!grown)
        return;
    pulse.cards.next = grown;
    struct card *card = &grown[pulse.cards.next_count++];
    *card = (struct card){.index = info->index};
    const char *label = pa_proplist_gets(info->proplist, PA_PROP_DEVICE_DESCRIPTION);
    copy(card->label, sizeof card->label, label && *label ? label : info->name);
    copy(card->active, sizeof card->active, info->active_profile2 ? info->active_profile2->name : "");
    card->profiles = calloc(info->n_profiles ? info->n_profiles : 1, sizeof *card->profiles);
    for (uint32_t i = 0; card->profiles && i < info->n_profiles; ++i) {
        const pa_card_profile_info2 *profile = info->profiles2[i];
        struct profile *to = &card->profiles[card->profile_count++];
        copy(to->name, sizeof to->name, profile->name);
        copy(to->label, sizeof to->label, profile->description);
        to->available = profile->available != 0;
    }
}

static void list_all(pa_context *context, unsigned which)
{
    if (which & 1)
        forget(pa_context_get_sink_info_list(context, listed_sink, NULL));
    if (which & 2)
        forget(pa_context_get_source_info_list(context, listed_source, NULL));
    if (which & 4)
        forget(pa_context_get_sink_input_info_list(context, listed_stream, NULL));
    if (which & 8)
        forget(pa_context_get_card_info_list(context, listed_card, NULL));
    if (which & 16)
        forget(pa_context_get_source_output_info_list(context, listed_recorder, NULL));
}

static void clear_lists(void)
{
    struct nodes *all[] = {&pulse.sinks, &pulse.sources, &pulse.streams, &pulse.recorders};
    for (size_t i = 0; i < 4; ++i) {
        free(all[i]->items);
        free(all[i]->next);
        *all[i] = (struct nodes){0};
    }
    free_cards(pulse.cards.items, pulse.cards.count);
    free_cards(pulse.cards.next, pulse.cards.next_count);
    pulse.cards = (struct cards){0};
}

/* Meters */

static void meter_read(pa_stream *stream, size_t length, void *data)
{
    (void)length;
    struct meter *meter = data;
    const void *samples;
    size_t size;
    while (pa_stream_readable_size(stream) > 0) {
        if (pa_stream_peek(stream, &samples, &size) < 0 || !size)
            return;
        if (samples && size >= sizeof(float)) {
            float peak = ((const float *)samples)[size / sizeof(float) - 1];
            meter->peak = peak < 0 ? 0 : peak > 1 ? 1 : peak;
            meter->at = now_seconds();
            if (!pulse.meter_moved) {
                pulse.meter_moved = true;
                poke();
            }
        }
        pa_stream_drop(stream);
    }
}

static void meter_close(struct meter *meter)
{
    if (meter->stream) {
        pa_stream_set_read_callback(meter->stream, NULL, NULL);
        pa_stream_disconnect(meter->stream);
        pa_stream_unref(meter->stream);
    }
    free(meter);
}

/* A mic's meter keeps it open, which is the point; a monitor's doesn't
   keep an idle output awake. */
static void meter_open(struct meter *meter, bool monitor)
{
    static const pa_sample_spec spec = {.format = PA_SAMPLE_FLOAT32NE, .rate = 25, .channels = 1};
    meter->stream = pa_stream_new(pulse.context, "Peak meter", &spec, NULL);
    if (!meter->stream)
        return;
    pa_buffer_attr attributes = {.maxlength = (uint32_t)-1, .fragsize = sizeof(float)};
    char device[16];
    snprintf(device, sizeof device, "%u", meter->source);
    pa_stream_set_read_callback(meter->stream, meter_read, meter);
    pa_stream_flags_t flags = PA_STREAM_DONT_MOVE | PA_STREAM_PEAK_DETECT | PA_STREAM_ADJUST_LATENCY;
    if (monitor)
        flags |= PA_STREAM_DONT_INHIBIT_AUTO_SUSPEND;
    if (pa_stream_connect_record(meter->stream, device, &attributes, flags) < 0) {
        pa_stream_unref(meter->stream);
        meter->stream = NULL;
    }
}

/* Close the meters no binding has read for a second. With the lock. */
static void meters_trim(double now)
{
    size_t kept = 0;
    for (size_t i = 0; i < pulse.meter_count; ++i) {
        if (now - pulse.meters[i]->wanted > 1 || !pulse.connected) {
            meter_close(pulse.meters[i]);
            continue;
        }
        pulse.meters[kept++] = pulse.meters[i];
    }
    pulse.meter_count = kept;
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
                                        PA_SUBSCRIPTION_MASK_SOURCE | PA_SUBSCRIPTION_MASK_SINK_INPUT |
                                        PA_SUBSCRIPTION_MASK_CARD | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT,
                                    NULL, NULL));
        forget(pa_context_get_server_info(context, got_server, NULL));
        list_all(context, 31);
        break;
    case PA_CONTEXT_FAILED:
    case PA_CONTEXT_TERMINATED: {
        /* The server went away (or isn't up yet): try again in 2 s. */
        pulse.connected = false;
        pulse.output.present = pulse.input.present = false;
        meters_trim(now_seconds());
        clear_lists();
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
    pa_proplist_sets(properties, PA_PROP_APPLICATION_NAME, "callia");
    pa_proplist_sets(properties, PA_PROP_APPLICATION_ID, "callia");
    pulse.context = pa_context_new_with_proplist(pa_threaded_mainloop_get_api(pulse.loop), "callia", properties);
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
        pa_threaded_mainloop_lock(pulse.loop);
        for (size_t i = 0; i < pulse.meter_count; ++i)
            meter_close(pulse.meters[i]);
        pulse.meter_count = 0;
        pa_threaded_mainloop_unlock(pulse.loop);
        pa_threaded_mainloop_stop(pulse.loop);
        if (pulse.context) {
            pa_context_set_state_callback(pulse.context, NULL, NULL); /* Disconnecting mustn't free it under us. */
            pa_context_disconnect(pulse.context);
            pa_context_unref(pulse.context);
        }
        pa_threaded_mainloop_free(pulse.loop);
        clear_lists();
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
    if (read(pulse.wake, &count, sizeof count) != sizeof count)
        return;
    pa_threaded_mainloop_lock(pulse.loop);
    bool moved = pulse.meter_moved, dirty = pulse.dirty;
    pulse.meter_moved = pulse.dirty = false;
    meters_trim(now_seconds());
    pa_threaded_mainloop_unlock(pulse.loop);
    /* Peaks come 25 times a second: only what reads meters builds again. */
    services_changed((moved ? WATCH_METER : 0) | (dirty ? WATCH_AUDIO : 0));
}

/* When the meters next need trimming: a second after the last read. */
double audio_deadline(void)
{
    if (!pulse.loop)
        return -1;
    pa_threaded_mainloop_lock(pulse.loop);
    double soonest = -1;
    for (size_t i = 0; i < pulse.meter_count; ++i) {
        double at = pulse.meters[i]->wanted + 1.05;
        if (soonest < 0 || at < soonest)
            soonest = at;
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return soonest;
}

void audio_tick(double now)
{
    if (!pulse.loop || !pulse.meter_count)
        return;
    pa_threaded_mainloop_lock(pulse.loop);
    meters_trim(now);
    pa_threaded_mainloop_unlock(pulse.loop);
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


/* The mixer's lists, for Lua. */

static double node_volume(const struct node *node)
{
    return round((double)pa_cvolume_avg(&node->volume) / PA_VOLUME_NORM * 1000) / 1000;
}

static void push_device(lua_State *L, const struct node *node, bool is_default, bool input)
{
    lua_createtable(L, 0, 10);
    lua_pushinteger(L, node->index);
    lua_setfield(L, -2, "id");
    lua_pushstring(L, node->label);
    lua_setfield(L, -2, "name");
    lua_pushstring(L, node->kind);
    lua_setfield(L, -2, "kind");
    lua_pushnumber(L, node_volume(node));
    lua_setfield(L, -2, "volume");
    lua_pushboolean(L, node->muted);
    lua_setfield(L, -2, "muted");
    lua_pushboolean(L, is_default);
    lua_setfield(L, -2, "default");
    lua_pushboolean(L, node->running);
    lua_setfield(L, -2, "playing");
    /* What audio.meter takes: an output's monitor, or the input itself. */
    uint32_t meter = input ? node->index : node->monitor;
    if (meter != PA_INVALID_INDEX) {
        lua_pushinteger(L, meter);
        lua_setfield(L, -2, "meter");
    }
    if (node->is_monitor) {
        lua_pushboolean(L, true);
        lua_setfield(L, -2, "monitor");
    }
}

/* audio.outputs(), audio.inputs({ monitors = true }): every device, in the
   server's order, each { id, name, kind, volume, muted, default, playing,
   meter }. */
static int audio_devices(lua_State *L)
{
    bool input = lua_toboolean(L, lua_upvalueindex(1));
    bool monitors = false;
    if (lua_istable(L, 1)) {
        lua_getfield(L, 1, "monitors");
        monitors = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }
    script_reads(L, WATCH_AUDIO);
    lua_newtable(L);
    if (!pulse.loop)
        return 1;
    pa_threaded_mainloop_lock(pulse.loop);
    const struct nodes *nodes = input ? &pulse.sources : &pulse.sinks;
    const char *default_name = input ? pulse.source_name : pulse.sink_name;
    int n = 0;
    for (size_t i = 0; i < nodes->count; ++i) {
        if (nodes->items[i].is_monitor && !monitors)
            continue;
        push_device(L, &nodes->items[i], strcmp(nodes->items[i].name, default_name) == 0, input);
        lua_rawseti(L, -2, ++n);
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 1;
}

/* audio.recorders(): the apps taking sound in, each { id, app, icon,
   input, active }: a microphone in use. Not callia's own meters. */
static int audio_recorders(lua_State *L)
{
    script_reads(L, WATCH_AUDIO);
    lua_newtable(L);
    if (!pulse.loop)
        return 1;
    pa_threaded_mainloop_lock(pulse.loop);
    for (size_t i = 0; i < pulse.recorders.count; ++i) {
        const struct node *node = &pulse.recorders.items[i];
        const struct node *from = find_node(pulse.sources.items, pulse.sources.count, node->sink);
        if (from && from->is_monitor)
            continue;
        lua_createtable(L, 0, 5);
        lua_pushinteger(L, node->index);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, node->label);
        lua_setfield(L, -2, "app");
        if (node->icon[0]) {
            lua_pushstring(L, node->icon);
            lua_setfield(L, -2, "icon");
        }
        lua_pushinteger(L, node->sink);
        lua_setfield(L, -2, "input");
        lua_pushboolean(L, !node->corked);
        lua_setfield(L, -2, "active");
        lua_rawseti(L, -2, (lua_Integer)lua_rawlen(L, -2) + 1);
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 1;
}

/* audio.streams(): what applications play, each { id, app, title, icon,
   volume, muted, output, playing, adjustable }; icon is a name for
   apps.icon(). */
static int audio_streams(lua_State *L)
{
    script_reads(L, WATCH_AUDIO);
    lua_newtable(L);
    if (!pulse.loop)
        return 1;
    pa_threaded_mainloop_lock(pulse.loop);
    for (size_t i = 0; i < pulse.streams.count; ++i) {
        const struct node *node = &pulse.streams.items[i];
        lua_createtable(L, 0, 9);
        lua_pushinteger(L, node->index);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, node->label);
        lua_setfield(L, -2, "app");
        lua_pushstring(L, node->detail);
        lua_setfield(L, -2, "title");
        if (node->icon[0]) {
            lua_pushstring(L, node->icon);
            lua_setfield(L, -2, "icon");
        }
        lua_pushnumber(L, node_volume(node));
        lua_setfield(L, -2, "volume");
        lua_pushboolean(L, node->muted);
        lua_setfield(L, -2, "muted");
        if (node->sink != PA_INVALID_INDEX) {
            lua_pushinteger(L, node->sink);
            lua_setfield(L, -2, "output");
        }
        lua_pushboolean(L, !node->corked);
        lua_setfield(L, -2, "playing");
        lua_pushboolean(L, node->has_volume);
        lua_setfield(L, -2, "adjustable");
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 1;
}

/* audio.cards(): each sound card { id, name, profile, profiles = { { name,
   label, available } } }. */
static int audio_cards(lua_State *L)
{
    script_reads(L, WATCH_AUDIO);
    lua_newtable(L);
    if (!pulse.loop)
        return 1;
    pa_threaded_mainloop_lock(pulse.loop);
    for (size_t i = 0; i < pulse.cards.count; ++i) {
        const struct card *card = &pulse.cards.items[i];
        lua_createtable(L, 0, 4);
        lua_pushinteger(L, card->index);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, card->label);
        lua_setfield(L, -2, "name");
        lua_pushstring(L, card->active);
        lua_setfield(L, -2, "profile");
        lua_createtable(L, (int)card->profile_count, 0);
        for (size_t j = 0; j < card->profile_count; ++j) {
            lua_createtable(L, 0, 3);
            lua_pushstring(L, card->profiles[j].name);
            lua_setfield(L, -2, "name");
            lua_pushstring(L, card->profiles[j].label);
            lua_setfield(L, -2, "label");
            lua_pushboolean(L, card->profiles[j].available);
            lua_setfield(L, -2, "available");
            lua_rawseti(L, -2, (lua_Integer)j + 1);
        }
        lua_setfield(L, -2, "profiles");
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 1;
}

/* audio.meter(source): the peak on the level's scale (0 to 1), or nil
   without a recent one. Reading it keeps the meter open; a binding that
   reads it builds again as the peak moves. */
static int audio_meter(lua_State *L)
{
    lua_Integer source = luaL_checkinteger(L, 1);
    script_reads(L, WATCH_METER);
    if (!pulse.loop || source < 0 || source >= PA_INVALID_INDEX) {
        lua_pushnil(L);
        return 1;
    }
    double now = now_seconds();
    pa_threaded_mainloop_lock(pulse.loop);
    struct meter *meter = NULL;
    for (size_t i = 0; i < pulse.meter_count && !meter; ++i) {
        if (pulse.meters[i]->source == (uint32_t)source)
            meter = pulse.meters[i];
    }
    if (!meter && pulse.connected && pulse.meter_count < MAX_METERS) {
        meter = calloc(1, sizeof *meter);
        if (meter) {
            meter->source = (uint32_t)source;
            const struct node *node = find_node(pulse.sources.items, pulse.sources.count, (uint32_t)source);
            meter_open(meter, !node || node->is_monitor);
            pulse.meters[pulse.meter_count++] = meter;
        }
    }
    if (meter)
        meter->wanted = now;
    bool fresh = meter && meter->at > 0 && now - meter->at < 0.3;
    double level = fresh ? (double)pa_sw_volume_from_linear(meter->peak) / PA_VOLUME_NORM : 0;
    pa_threaded_mainloop_unlock(pulse.loop);
    if (fresh)
        lua_pushnumber(L, level > 1 ? 1 : level);
    else
        lua_pushnil(L);
    return 1;
}

/* Changes: kind is "output", "input" or "stream". */

static struct nodes *nodes_of(lua_State *L, int argument)
{
    static const char *const kinds[] = {"output", "input", "stream", NULL};
    int kind = luaL_checkoption(L, argument, NULL, kinds);
    return kind == 0 ? &pulse.sinks : kind == 1 ? &pulse.sources : &pulse.streams;
}

/* audio.set_level(kind, id, volume): 1 is 100%, up to 1.5. */
static int audio_set_level(lua_State *L)
{
    script_no_binding(L, "audio.set_level()");
    struct nodes *nodes = nodes_of(L, 1);
    lua_Integer id = luaL_checkinteger(L, 2);
    double volume = luaL_checknumber(L, 3);
    volume = volume < 0 ? 0 : volume > 1.5 ? 1.5 : volume;
    if (!pulse.loop)
        return 0;
    pa_threaded_mainloop_lock(pulse.loop);
    struct node *node = find_node(nodes->items, nodes->count, (uint32_t)id);
    if (pulse.connected && node && (nodes != &pulse.streams || node->has_volume)) {
        pa_cvolume channels = node->volume;
        pa_cvolume_scale(&channels, (pa_volume_t)lround(volume * PA_VOLUME_NORM));
        if (nodes == &pulse.sinks)
            forget(pa_context_set_sink_volume_by_index(pulse.context, node->index, &channels, NULL, NULL));
        else if (nodes == &pulse.sources)
            forget(pa_context_set_source_volume_by_index(pulse.context, node->index, &channels, NULL, NULL));
        else
            forget(pa_context_set_sink_input_volume(pulse.context, node->index, &channels, NULL, NULL));
        node->volume = channels;
        node->target = volume;
        node->target_until = now_seconds() + 0.5;
        pulse.dirty = true;
        poke();
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 0;
}

/* audio.set_mute(kind, id, muted): muted true, false, or nil to toggle. */
static int audio_set_mute(lua_State *L)
{
    script_no_binding(L, "audio.set_mute()");
    struct nodes *nodes = nodes_of(L, 1);
    lua_Integer id = luaL_checkinteger(L, 2);
    int wanted = lua_isnoneornil(L, 3) ? -1 : lua_toboolean(L, 3);
    if (!pulse.loop)
        return 0;
    pa_threaded_mainloop_lock(pulse.loop);
    struct node *node = find_node(nodes->items, nodes->count, (uint32_t)id);
    if (pulse.connected && node) {
        bool value = wanted < 0 ? !node->muted : wanted != 0;
        if (nodes == &pulse.sinks)
            forget(pa_context_set_sink_mute_by_index(pulse.context, node->index, value, NULL, NULL));
        else if (nodes == &pulse.sources)
            forget(pa_context_set_source_mute_by_index(pulse.context, node->index, value, NULL, NULL));
        else
            forget(pa_context_set_sink_input_mute(pulse.context, node->index, value, NULL, NULL));
        node->muted = node->target_muted = value;
        node->muted_until = now_seconds() + 0.5;
        pulse.dirty = true;
        poke();
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 0;
}

/* audio.set_default(kind, id): the output or input everything uses. */
static int audio_set_default(lua_State *L)
{
    script_no_binding(L, "audio.set_default()");
    struct nodes *nodes = nodes_of(L, 1);
    lua_Integer id = luaL_checkinteger(L, 2);
    if (nodes == &pulse.streams)
        return luaL_argerror(L, 1, "a stream can't be the default: \"output\" or \"input\"");
    if (!pulse.loop)
        return 0;
    pa_threaded_mainloop_lock(pulse.loop);
    struct node *node = find_node(nodes->items, nodes->count, (uint32_t)id);
    if (pulse.connected && node) {
        if (nodes == &pulse.sinks) {
            forget(pa_context_set_default_sink(pulse.context, node->name, NULL, NULL));
            snprintf(pulse.sink_name, sizeof pulse.sink_name, "%s", node->name);
        } else {
            forget(pa_context_set_default_source(pulse.context, node->name, NULL, NULL));
            snprintf(pulse.source_name, sizeof pulse.source_name, "%s", node->name);
        }
        pulse.dirty = true;
        poke();
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 0;
}

/* audio.move_stream(id, output): play a stream on another output. */
static int audio_move_stream(lua_State *L)
{
    script_no_binding(L, "audio.move_stream()");
    lua_Integer id = luaL_checkinteger(L, 1), sink = luaL_checkinteger(L, 2);
    if (!pulse.loop)
        return 0;
    pa_threaded_mainloop_lock(pulse.loop);
    struct node *node = find_node(pulse.streams.items, pulse.streams.count, (uint32_t)id);
    if (pulse.connected && node && find_node(pulse.sinks.items, pulse.sinks.count, (uint32_t)sink)) {
        forget(pa_context_move_sink_input_by_index(pulse.context, node->index, (uint32_t)sink, NULL, NULL));
        node->sink = (uint32_t)sink;
        pulse.dirty = true;
        poke();
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 0;
}

/* audio.set_profile(card, name): HDMI, Bluetooth A2DP or HFP, Off, … */
static int audio_set_profile(lua_State *L)
{
    script_no_binding(L, "audio.set_profile()");
    lua_Integer id = luaL_checkinteger(L, 1);
    const char *name = luaL_checkstring(L, 2);
    if (!pulse.loop)
        return 0;
    pa_threaded_mainloop_lock(pulse.loop);
    for (size_t i = 0; pulse.connected && i < pulse.cards.count; ++i) {
        struct card *card = &pulse.cards.items[i];
        if (card->index != (uint32_t)id)
            continue;
        forget(pa_context_set_card_profile_by_index(pulse.context, card->index, name, NULL, NULL));
        snprintf(card->active, sizeof card->active, "%s", name);
        pulse.dirty = true;
        poke();
    }
    pa_threaded_mainloop_unlock(pulse.loop);
    return 0;
}

static void function(lua_State *L, const char *name, lua_CFunction function)
{
    lua_pushcfunction(L, function);
    lua_setfield(L, -2, name);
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
    closure(L, "outputs", audio_devices, false);
    closure(L, "inputs", audio_devices, true);
    function(L, "streams", audio_streams);
    function(L, "recorders", audio_recorders);
    function(L, "cards", audio_cards);
    function(L, "meter", audio_meter);
    function(L, "set_level", audio_set_level);
    function(L, "set_mute", audio_set_mute);
    function(L, "set_default", audio_set_default);
    function(L, "move_stream", audio_move_stream);
    function(L, "set_profile", audio_set_profile);
    lua_setglobal(L, "audio");
}
