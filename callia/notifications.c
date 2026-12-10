#define _GNU_SOURCE
#include "callia.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <lauxlib.h>
#include <lua.h>
#include <systemd/sd-bus.h>

#include "desk.h"

/* The notification server (org.freedesktop.Notifications, spec 1.2) on
   the session bus, with org.desk.Notify beside it for the notify command:
   the cards on screen and the ones waiting for a place, expiry, history,
   do not disturb. notifications.lua draws them. The name is asked for in
   a queue, so with another server running callia takes over when it quits. */

#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
#define DESK_PATH "/org/desk/Notify"
#define DESK_INTERFACE "org.desk.Notify"
#define RETRY_SECONDS 3.0
#define HOVER_GRACE 1.0 /* Added to every timer when the pointer leaves. */

enum {
    CLOSE_EXPIRED = 1,
    CLOSE_DISMISSED = 2,
    CLOSE_CALLED = 3,
    CLOSE_UNDEFINED = 4,
    CLOSE_INVOKED = 100, /* Internal: an action ran; senders are told 2. */
};

enum { URGENCY_LOW, URGENCY_NORMAL, URGENCY_CRITICAL };

/* What a sender can make callia keep. Longer strings are cut. */
enum {
    MAX_APP = 256,
    MAX_SUMMARY = 1024,
    MAX_BODY = 16384,
    MAX_PATH_BYTES = 4096,
    MAX_LABEL = 128,
    MAX_ACTIONS = 3,
    MAX_WAITING = 256,
    MAX_IMAGE_SIDE = 2048,
};

struct action {
    char *key, *label;
};

struct note {
    uint32_t id;
    char *app, *summary, *body;
    char *image;   /* A file, or a memory: name for image-data; NULL. */
    bool memory;   /* image is a memory image of its own. */
    char *icon;    /* An icon theme name, for components to look up; NULL. */
    char *desktop; /* The desktop-entry hint; NULL. */
    char *category; /* The category hint, such as im.received; NULL. */
    struct action actions[MAX_ACTIONS];
    int action_count;
    bool has_default;
    int urgency;
    int32_t timeout; /* As sent: -1 the server's, 0 never, else ms. */
    bool resident, transient;
    int64_t received; /* Unix seconds. */
    bool unread;      /* In history, not yet seen. */
    bool closed_sent; /* NotificationClosed went out: its actions are gone. */
    bool shown;       /* A card on screen, not waiting. */
    uint64_t seq;     /* Shown order; the highest is the newest. */
    bool timed;
    double deadline, remaining; /* Monotonic seconds; remaining while held. */
    /* Posted from inside callia (notifications_post): its actions come
       here with its tag, not over the bus. */
    void (*on_action)(const char *key, const char *tag);
    char *tag;
};

static struct {
    sd_bus *bus;
    double retry;
    bool owner; /* The name is ours. */
    struct note **notes; /* On screen and waiting, in arrival order. */
    size_t count, capacity;
    struct note **history; /* Oldest first. */
    size_t history_count, history_capacity;
    uint32_t next_id;
    uint64_t next_seq, next_image;
    bool dnd, held, viewing;
    uint32_t unread;
    double timeout; /* Seconds; low urgency gets 60%. */
    int max_visible, history_size;
} n = {.timeout = 6, .max_visible = 4, .history_size = 100};

static void changed(void)
{
    services_changed(WATCH_NOTIFICATIONS);
}

static void *grow(void *array, size_t *capacity, size_t needed, size_t size)
{
    if (needed <= *capacity)
        return array;
    size_t next = *capacity ? *capacity * 2 : 8;
    while (next < needed)
        next *= 2;
    void *larger = reallocarray(array, next, size);
    if (larger)
        *capacity = next;
    return larger;
}

/* A copy of text cut to at most cap bytes on a character boundary, with
   control characters other than newlines (where kept) turned into spaces
   and carriage returns dropped. sd-bus has checked it's UTF-8. */
static char *clean(const char *text, size_t cap, bool newlines)
{
    size_t length = strlen(text);
    if (length > cap) {
        length = cap;
        while (length > 0 && ((unsigned char)text[length] & 0xc0) == 0x80)
            --length;
    }
    char *copy = malloc(length + 1);
    if (!copy)
        return NULL;
    size_t out = 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\r')
            continue;
        if (c == '\n' && newlines)
            copy[out++] = '\n';
        else if (c < 0x20 || c == 0x7f)
            copy[out++] = ' ';
        else
            copy[out++] = (char)c;
    }
    /* No white space at the ends. */
    while (out > 0 && isspace((unsigned char)copy[out - 1]))
        --out;
    copy[out] = '\0';
    size_t start = 0;
    while (isspace((unsigned char)copy[start]))
        ++start;
    if (start)
        memmove(copy, copy + start, out - start + 1);
    return copy;
}

/* Notes */

static void note_free(struct note *note)
{
    if (note->memory)
        render_image_drop(note->image);
    free(note->app);
    free(note->summary);
    free(note->body);
    free(note->image);
    free(note->icon);
    free(note->desktop);
    free(note->category);
    free(note->tag);
    for (int i = 0; i < note->action_count; ++i) {
        free(note->actions[i].key);
        free(note->actions[i].label);
    }
    free(note);
}

static struct note *note_find(uint32_t id)
{
    for (size_t i = 0; i < n.count; ++i)
        if (n.notes[i]->id == id)
            return n.notes[i];
    return NULL;
}

static struct note *history_find(uint32_t id)
{
    for (size_t i = 0; i < n.history_count; ++i)
        if (n.history[i]->id == id)
            return n.history[i];
    return NULL;
}

static double note_timeout(const struct note *note)
{
    if (note->timeout > 0)
        return note->timeout / 1000.0;
    if (note->timeout == 0 || note->urgency == URGENCY_CRITICAL)
        return 0;
    return note->urgency == URGENCY_LOW ? n.timeout * 0.6 : n.timeout;
}

static void note_start_timer(struct note *note)
{
    double timeout = note_timeout(note);
    note->timed = timeout > 0;
    note->remaining = timeout;
    note->deadline = now_seconds() + timeout;
}

static size_t shown_count(void)
{
    size_t shown = 0;
    for (size_t i = 0; i < n.count; ++i)
        shown += n.notes[i]->shown;
    return shown;
}

/* Fill free places from the waiting ones: critical first, then oldest. */
static void promote(void)
{
    size_t shown = shown_count();
    while (shown < (size_t)n.max_visible) {
        struct note *next = NULL;
        for (size_t i = 0; i < n.count; ++i) {
            struct note *note = n.notes[i];
            if (!note->shown && (!next || (note->urgency == URGENCY_CRITICAL && next->urgency != URGENCY_CRITICAL)))
                next = note;
        }
        if (!next)
            break;
        next->shown = true;
        next->seq = ++n.next_seq;
        note_start_timer(next);
        if (n.held)
            next->remaining = note_timeout(next);
        ++shown;
    }
}

static void emit_closed(uint32_t id, uint32_t reason)
{
    if (n.bus)
        sd_bus_emit_signal(n.bus, PATH, NAME, "NotificationClosed", "uu", id, reason);
}

static void emit_property(const char *property)
{
    if (n.bus)
        sd_bus_emit_properties_changed(n.bus, DESK_PATH, DESK_INTERFACE, property, NULL);
}

static void unread_sync(void)
{
    uint32_t unread = 0;
    for (size_t i = 0; i < n.history_count; ++i)
        unread += n.history[i]->unread;
    if (unread != n.unread) {
        n.unread = unread;
        emit_property("Unread");
    }
}

/* History. With the persistence capability a notification lives on there
   until it's invoked, removed or cleared, so senders only hear it closed
   then, and its actions keep working from the history. */

static void history_remove_at(size_t index)
{
    memmove(&n.history[index], &n.history[index + 1], (n.history_count - index - 1) * sizeof *n.history);
    --n.history_count;
}

static void history_trim(void)
{
    while (n.history_count > (size_t)n.history_size) {
        struct note *oldest = n.history[0];
        history_remove_at(0);
        if (!oldest->closed_sent)
            emit_closed(oldest->id, CLOSE_EXPIRED);
        note_free(oldest);
    }
}

/* Keep one that left the screen (or never reached it). Transient ones aren't kept. */
static void history_add(struct note *note, bool unread)
{
    note->shown = false;
    struct note **history = NULL;
    if (!note->transient && n.history_size > 0)
        history = grow(n.history, &n.history_capacity, n.history_count + 1, sizeof *history);
    if (!history) {
        if (!note->closed_sent)
            emit_closed(note->id, CLOSE_EXPIRED);
        note_free(note);
        return;
    }
    n.history = history;
    note->unread = unread && !n.viewing;
    n.history[n.history_count++] = note;
    history_trim();
    unread_sync();
}

static void history_remove(struct note *note, uint32_t reason)
{
    for (size_t i = 0; i < n.history_count; ++i) {
        if (n.history[i] == note) {
            history_remove_at(i);
            break;
        }
    }
    if (!note->closed_sent)
        emit_closed(note->id, reason == CLOSE_INVOKED ? CLOSE_DISMISSED : reason);
    note_free(note);
    unread_sync();
}

static void history_clear(void)
{
    while (n.history_count) {
        struct note *note = n.history[--n.history_count];
        if (!note->closed_sent)
            emit_closed(note->id, CLOSE_DISMISSED);
        note_free(note);
    }
    unread_sync();
}

static void drop_actions(struct note *note)
{
    for (int i = 0; i < note->action_count; ++i) {
        free(note->actions[i].key);
        free(note->actions[i].label);
    }
    note->action_count = 0;
    note->has_default = false;
}

/* Take a card (or a waiting one) off the screen. Expired and flooded-out
   ones go to history unread with no signal; dismissed ones are closed and
   kept as read; invoked and called-off ones are closed and gone. */
static void note_close(struct note *note, uint32_t reason)
{
    for (size_t i = 0; i < n.count; ++i) {
        if (n.notes[i] == note) {
            memmove(&n.notes[i], &n.notes[i + 1], (n.count - i - 1) * sizeof *n.notes);
            --n.count;
            break;
        }
    }
    switch (reason) {
    case CLOSE_EXPIRED:
    case CLOSE_UNDEFINED:
        history_add(note, true);
        break;
    case CLOSE_DISMISSED:
        emit_closed(note->id, CLOSE_DISMISSED);
        note->closed_sent = true;
        drop_actions(note);
        history_add(note, false);
        break;
    default:
        emit_closed(note->id, reason == CLOSE_INVOKED ? CLOSE_DISMISSED : reason);
        note_free(note);
        break;
    }
}

static void hold(bool on)
{
    if (on == n.held)
        return;
    double now = now_seconds();
    for (size_t i = 0; i < n.count; ++i) {
        struct note *note = n.notes[i];
        if (!note->shown || !note->timed)
            continue;
        if (on)
            note->remaining = note->deadline > now ? note->deadline - now : 0;
        else
            note->deadline = now + note->remaining + HOVER_GRACE;
    }
    n.held = on;
}

/* Do not disturb, kept in ~/.local/state/callia/notifications. */

static char *state_path(void)
{
    const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    char path[PATH_MAX];
    int length;
    if (state && state[0] == '/')
        length = snprintf(path, sizeof path, "%s/callia/notifications", state);
    else if (home && home[0])
        length = snprintf(path, sizeof path, "%s/.local/state/callia/notifications", home);
    else
        return NULL;
    return length > 0 && (size_t)length < sizeof path ? strdup(path) : NULL;
}

static void state_load(void)
{
    char *path = state_path();
    FILE *file = path ? fopen(path, "r") : NULL;
    char line[128];
    while (file && fgets(line, sizeof line, file)) {
        char *value = strchr(line, '=');
        if (!value || strncmp(line, "dnd", 3) != 0)
            continue;
        ++value;
        while (isspace((unsigned char)*value))
            ++value;
        value[strcspn(value, " \t\r\n")] = '\0';
        desk_parse_bool(value, &n.dnd);
    }
    if (file)
        fclose(file);
    free(path);
}

static void state_save(void)
{
    char *path = state_path();
    if (!path)
        return;
    char *slash = strrchr(path, '/');
    *slash = '\0';
    int error = desk_mkdirs(path, 0700);
    *slash = '/';
    DeskAtomic atomic;
    if (!error)
        error = desk_atomic_open(&atomic, path, 0600);
    if (!error) {
        fprintf(atomic.file, "# callia's notifications: do not disturb.\ndnd = %s\n", n.dnd ? "true" : "false");
        error = desk_atomic_commit(&atomic, true);
        desk_atomic_abort(&atomic);
    }
    if (error)
        fprintf(stderr, "callia: can't save %s: %s\n", path, strerror(error));
    free(path);
}

static void set_dnd(bool on)
{
    if (on == n.dnd)
        return;
    n.dnd = on;
    state_save();
    emit_property("Dnd");
    changed();
}

/* Reading the hints */

struct image {
    unsigned char *pixels; /* Premultiplied RGBA. */
    int width, height;
};

struct hints {
    int urgency;
    bool resident, transient, has_value;
    struct image image_data, icon_data; /* image-data (or image_data), and the old icon_data. */
    char *image_path, *desktop_entry, *category;
};

static void hints_free(struct hints *hints)
{
    free(hints->image_data.pixels);
    free(hints->icon_data.pixels);
    free(hints->image_path);
    free(hints->desktop_entry);
    free(hints->category);
}

static int read_number(sd_bus_message *m, char type, int64_t *value)
{
    union {
        uint8_t y;
        int b;
        int16_t n;
        uint16_t q;
        int32_t i;
        uint32_t u;
        int64_t x;
        uint64_t t;
    } v;
    int r = sd_bus_message_read_basic(m, type, &v);
    if (r < 0)
        return r;
    switch (type) {
    case 'y': *value = v.y; break;
    case 'b': *value = v.b; break;
    case 'n': *value = v.n; break;
    case 'q': *value = v.q; break;
    case 'i': *value = v.i; break;
    case 'u': *value = v.u; break;
    case 'x': *value = v.x; break;
    default: *value = v.t > INT64_MAX ? INT64_MAX : (int64_t)v.t; break;
    }
    return r;
}

static bool is_number(const char *type)
{
    return type[0] && !type[1] && strchr("ybnqiuxt", type[0]);
}

/* The image-data hint: width, height, rowstride, has alpha, bits per
   sample, channels and the bytes, checked against each other before any
   byte is read. */
static int read_image(sd_bus_message *m, struct image *image)
{
    int32_t width, height, stride, bits, channels;
    int alpha;
    const void *data;
    size_t size;
    int r = sd_bus_message_enter_container(m, 'r', "iiibiiay");
    if (r >= 0)
        r = sd_bus_message_read(m, "iiibii", &width, &height, &stride, &alpha, &bits, &channels);
    if (r >= 0)
        r = sd_bus_message_read_array(m, 'y', &data, &size);
    if (r < 0)
        return r;
    free(image->pixels);
    *image = (struct image){0};
    if (width >= 1 && height >= 1 && width <= MAX_IMAGE_SIDE && height <= MAX_IMAGE_SIDE && bits == 8 &&
        channels == (alpha ? 4 : 3) && stride >= width * channels &&
        size >= (size_t)stride * (size_t)(height - 1) + (size_t)width * (size_t)channels &&
        (image->pixels = malloc((size_t)width * (size_t)height * 4))) {
        for (int y = 0; y < height; ++y) {
            const uint8_t *row = (const uint8_t *)data + (size_t)y * (size_t)stride;
            for (int x = 0; x < width; ++x) {
                const uint8_t *p = row + (size_t)x * (size_t)channels;
                unsigned a = alpha ? p[3] : 255;
                unsigned char *out = image->pixels + ((size_t)y * (size_t)width + (size_t)x) * 4;
                out[0] = (unsigned char)((p[0] * a + 127) / 255);
                out[1] = (unsigned char)((p[1] * a + 127) / 255);
                out[2] = (unsigned char)((p[2] * a + 127) / 255);
                out[3] = (unsigned char)a;
            }
        }
        image->width = width;
        image->height = height;
    }
    return sd_bus_message_exit_container(m);
}

static int read_hint(sd_bus_message *m, const char *key, const char *type, struct hints *hints)
{
    int64_t number;
    const char *text;
    if (strcmp(key, "urgency") == 0 && is_number(type)) {
        int r = read_number(m, type[0], &number);
        if (r >= 0)
            hints->urgency = number <= 0 ? URGENCY_LOW : number >= 2 ? URGENCY_CRITICAL : URGENCY_NORMAL;
        return r;
    }
    if ((strcmp(key, "resident") == 0 || strcmp(key, "transient") == 0) && is_number(type)) {
        int r = read_number(m, type[0], &number);
        if (r >= 0)
            *(key[0] == 'r' ? &hints->resident : &hints->transient) = number != 0;
        return r;
    }
    if (strcmp(key, "value") == 0 && is_number(type)) {
        int r = read_number(m, type[0], &number);
        hints->has_value = r >= 0;
        return r;
    }
    if ((strcmp(key, "image-data") == 0 || strcmp(key, "image_data") == 0) && strcmp(type, "(iiibiiay)") == 0)
        return read_image(m, &hints->image_data);
    if (strcmp(key, "icon_data") == 0 && strcmp(type, "(iiibiiay)") == 0)
        return read_image(m, &hints->icon_data);
    if ((strcmp(key, "image-path") == 0 || strcmp(key, "image_path") == 0 || strcmp(key, "desktop-entry") == 0 ||
         strcmp(key, "category") == 0) &&
        strcmp(type, "s") == 0) {
        int r = sd_bus_message_read_basic(m, 's', &text);
        if (r < 0)
            return r;
        char **slot = key[0] == 'd' ? &hints->desktop_entry : key[0] == 'c' ? &hints->category : &hints->image_path;
        free(*slot);
        *slot = clean(text, MAX_PATH_BYTES, false);
        return r;
    }
    /* category, sound-file, sound-name, suppress-sound, x-* and the rest. */
    return sd_bus_message_skip(m, type);
}

static int read_hints(sd_bus_message *m, struct hints *hints)
{
    int r = sd_bus_message_enter_container(m, 'a', "{sv}");
    if (r < 0)
        return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char *key, *type;
        char kind;
        if ((r = sd_bus_message_read_basic(m, 's', &key)) < 0 || (r = sd_bus_message_peek_type(m, &kind, &type)) < 0 ||
            (r = sd_bus_message_enter_container(m, 'v', type)) < 0 || (r = read_hint(m, key, type, hints)) < 0 ||
            (r = sd_bus_message_exit_container(m)) < 0 || (r = sd_bus_message_exit_container(m)) < 0)
            return r;
    }
    if (r < 0)
        return r;
    return sd_bus_message_exit_container(m);
}

/* A file:// URI's path, percent-decoded, or an absolute path as it is. */
static char *file_path(const char *text)
{
    if (strncmp(text, "file://", 7) != 0)
        return text[0] == '/' ? strdup(text) : NULL;
    const char *p = text + 7;
    if (*p != '/' && !(p = strchr(p, '/'))) /* file://host/path */
        return NULL;
    char *out = malloc(strlen(p) + 1);
    if (!out)
        return NULL;
    size_t o = 0;
    for (; *p; ++p) {
        if (p[0] == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
            char hex[3] = {p[1], p[2], 0};
            char c = (char)strtol(hex, NULL, 16);
            if (c == '\0') {
                free(out);
                return NULL;
            }
            out[o++] = c;
            p += 2;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = '\0';
    return out;
}

static bool use_image(struct note *note, struct image *image)
{
    char name[64];
    snprintf(name, sizeof name, "memory:notification/%llu", (unsigned long long)++n.next_image);
    if (!image->pixels || !render_image_put(name, image->pixels, image->width, image->height))
        return false;
    note->image = strdup(name);
    if (!note->image) {
        render_image_drop(name);
        return false;
    }
    note->memory = true;
    return true;
}

/* Fill a new note from the call. False when memory runs out. */
static bool note_fill(struct note *note, const char *app, const char *icon, const char *summary, const char *body,
                      char **actions, struct hints *hints, int32_t timeout)
{
    if (!app[0] && hints->desktop_entry)
        app = hints->desktop_entry;
    note->app = clean(app, MAX_APP, false);
    note->summary = clean(summary, MAX_SUMMARY, false);
    note->body = clean(body, MAX_BODY, true);
    if (!note->app || !note->summary || !note->body)
        return false;
    if (hints->desktop_entry && !(note->desktop = strdup(hints->desktop_entry)))
        return false;
    if (hints->category && !(note->category = strdup(hints->category)))
        return false;
    for (size_t i = 0; actions && actions[i] && actions[i + 1]; i += 2) {
        if (strcmp(actions[i], "default") == 0) {
            note->has_default = true;
            continue;
        }
        if (note->action_count == MAX_ACTIONS || !actions[i + 1][0])
            continue;
        struct action *action = &note->actions[note->action_count];
        action->key = strdup(actions[i]);
        action->label = clean(actions[i + 1], MAX_LABEL, false);
        if (!action->key || !action->label) {
            free(action->key);
            free(action->label);
            return false;
        }
        ++note->action_count;
    }
    note->urgency = hints->urgency;
    note->resident = hints->resident;
    note->transient = hints->transient;
    note->timeout = timeout < -1 ? -1 : timeout;
    note->received = (int64_t)time(NULL);

    /* The spec's order: image-data, image-path, the icon argument, icon_data.
       A name goes to the component, which looks it up in the icon theme. */
    if (use_image(note, &hints->image_data))
        return true;
    const char *names[] = {hints->image_path, icon};
    for (size_t i = 0; i < 2; ++i) {
        if (!names[i] || !names[i][0])
            continue;
        char *path = file_path(names[i]);
        if (path) {
            note->image = path;
            return true;
        }
        if (!note->icon && !strchr(names[i], '/') && !(note->icon = strdup(names[i])))
            return false;
    }
    if (!note->icon)
        use_image(note, &hints->icon_data);
    return true;
}

static uint32_t next_id(void)
{
    do
        ++n.next_id;
    while (n.next_id == 0 || note_find(n.next_id) || history_find(n.next_id));
    return n.next_id;
}

static void free_strv(char **strv)
{
    for (size_t i = 0; strv && strv[i]; ++i)
        free(strv[i]);
    free(strv);
}

/* D-Bus methods */

/* A new note shown (or kept in the history under do not disturb), or in
   place of the one it replaces; its ID, 0 when out of memory (it's freed). */
static uint32_t note_place(struct note *note, uint32_t replaces)
{
    struct note *old = replaces ? note_find(replaces) : NULL;
    struct note *kept = replaces && !old ? history_find(replaces) : NULL;
    uint32_t reuse = 0;
    if (kept && !kept->closed_sent) {
        /* Replacing one in history brings it back under its own ID. */
        reuse = kept->id;
        kept->closed_sent = true; /* No signal: it lives on as the new one. */
        history_remove(kept, CLOSE_DISMISSED);
    }
    if (!old && n.dnd && note->urgency != URGENCY_CRITICAL) {
        note->id = reuse ? reuse : next_id();
        uint32_t id = note->id;
        history_add(note, true);
        changed();
        return id;
    }
    if (old) {
        /* Replaced in place: same ID, same place. */
        note->id = old->id;
        note->shown = old->shown;
        note->seq = old->seq;
        for (size_t i = 0; i < n.count; ++i)
            if (n.notes[i] == old)
                n.notes[i] = note;
        note_free(old);
        if (note->shown) {
            note_start_timer(note);
            if (n.held)
                note->remaining = note_timeout(note);
        }
    } else {
        struct note **notes = grow(n.notes, &n.capacity, n.count + 1, sizeof *notes);
        if (!notes) {
            note_free(note);
            return 0;
        }
        n.notes = notes;
        note->id = reuse ? reuse : next_id();
        n.notes[n.count++] = note;
        promote();
        /* A flood is bounded: the oldest waiting ones go to history. */
        size_t waiting = n.count - shown_count();
        for (size_t i = 0; waiting > MAX_WAITING && i < n.count;) {
            if (!n.notes[i]->shown && n.notes[i] != note) {
                note_close(n.notes[i], CLOSE_UNDEFINED);
                --waiting;
            } else {
                ++i;
            }
        }
    }
    uint32_t id = note->id;
    changed();
    return id;
}

static int method_notify(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *app, *icon, *summary, *body;
    uint32_t replaces;
    char **actions = NULL;
    struct hints hints = {.urgency = URGENCY_NORMAL};
    int32_t timeout;
    int r = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &summary, &body);
    if (r >= 0)
        r = sd_bus_message_read_strv(m, &actions);
    if (r >= 0)
        r = read_hints(m, &hints);
    if (r >= 0)
        r = sd_bus_message_read_basic(m, 'i', &timeout);
    if (r >= 0 && hints.has_value) {
        /* A level popup (vol, notify osd): callia's OSD shows the changes
           itself, from the services. */
        hints_free(&hints);
        free_strv(actions);
        return sd_bus_reply_method_return(m, "u", replaces ? replaces : next_id());
    }
    struct note *note = NULL;
    if (r >= 0) {
        note = calloc(1, sizeof *note);
        if (!note || !note_fill(note, app, icon, summary, body, actions, &hints, timeout))
            r = -ENOMEM;
    }
    hints_free(&hints);
    free_strv(actions);
    if (r < 0) {
        if (note)
            note_free(note);
        return r;
    }

    uint32_t id = note_place(note, replaces);
    if (!id)
        return -ENOMEM;
    return sd_bus_reply_method_return(m, "u", id);
}

uint32_t notifications_post(const char *app, const char *icon, const char *summary, const char *body,
                            const char *const *actions, bool critical, const char *tag,
                            void (*on_action)(const char *key, const char *tag))
{
    struct hints hints = {.urgency = critical ? URGENCY_CRITICAL : URGENCY_NORMAL};
    struct note *note = calloc(1, sizeof *note);
    if (!note || !note_fill(note, app, icon, summary, body, (char **)actions, &hints, 0)) {
        if (note)
            note_free(note);
        return 0;
    }
    note->on_action = on_action;
    note->tag = tag ? strdup(tag) : NULL;
    return note_place(note, 0);
}

static int method_close(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    uint32_t id;
    int r = sd_bus_message_read_basic(m, 'u', &id);
    if (r < 0)
        return r;
    struct note *note = note_find(id), *kept = note ? NULL : history_find(id);
    if (note) {
        note_close(note, CLOSE_CALLED);
        promote();
        changed();
    } else if (kept) {
        history_remove(kept, CLOSE_CALLED);
        changed();
    }
    return sd_bus_reply_method_return(m, "");
}

static int method_capabilities(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    sd_bus_message *reply;
    int r = sd_bus_message_new_method_return(m, &reply);
    if (r < 0)
        return r;
    r = sd_bus_message_append(reply, "as", 7, "body", "body-markup", "body-hyperlinks", "body-images", "actions",
                              "icon-static", "persistence");
    if (r >= 0)
        r = sd_bus_send(NULL, reply, NULL);
    sd_bus_message_unref(reply);
    return r;
}

static int method_information(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    return sd_bus_reply_method_return(m, "ssss", "callia", "desktop", CALLIA_VERSION, "1.2");
}

static const sd_bus_vtable notify_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", method_notify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", method_close, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetCapabilities", "", "as", method_capabilities, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", method_information, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_SIGNAL("ActionInvoked", "us", 0),
    SD_BUS_VTABLE_END,
};

/* org.desk.Notify, for the notify command: the unread count, do not
   disturb, the history panel and clearing it. */

static int property_unread(sd_bus *bus, const char *path, const char *interface, const char *property,
                           sd_bus_message *reply, void *data, sd_bus_error *error)
{
    (void)bus, (void)path, (void)interface, (void)property, (void)data, (void)error;
    return sd_bus_message_append(reply, "u", n.unread);
}

static int property_dnd(sd_bus *bus, const char *path, const char *interface, const char *property,
                        sd_bus_message *reply, void *data, sd_bus_error *error)
{
    (void)bus, (void)path, (void)interface, (void)property, (void)data, (void)error;
    return sd_bus_message_append(reply, "b", (int)n.dnd);
}

static int method_set_dnd(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int on;
    int r = sd_bus_message_read_basic(m, 'b', &on);
    if (r < 0)
        return r;
    set_dnd(on);
    return sd_bus_reply_method_return(m, "b", (int)n.dnd);
}

static int method_toggle_dnd(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    set_dnd(!n.dnd);
    return sd_bus_reply_method_return(m, "b", (int)n.dnd);
}

/* The panel is the component's: it's told, and answers whether it'll be open. */
static int method_toggle_history(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    char *words[] = {"history", "toggle"};
    components_post(2, words);
    return sd_bus_reply_method_return(m, "b", (int)!n.viewing);
}

static int method_clear(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    history_clear();
    changed();
    return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable desk_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Unread", "u", property_unread, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("Dnd", "b", property_dnd, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_METHOD("SetDnd", "b", "b", method_set_dnd, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ToggleDnd", "", "b", method_toggle_dnd, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ToggleHistory", "", "b", method_toggle_history, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Clear", "", "", method_clear, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

/* The bus */

static int name_acquired(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name;
    if (sd_bus_message_read_basic(m, 's', &name) > 0 && strcmp(name, NAME) == 0) {
        bool owner = strcmp(sd_bus_message_get_member(m), "NameAcquired") == 0;
        if (owner != n.owner) {
            n.owner = owner;
            if (!owner)
                fprintf(stderr, "callia: another notification server took over\n");
            changed();
        }
    }
    return 0;
}

static int name_reply(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const sd_bus_error *failed = sd_bus_message_get_error(m);
    uint32_t result = 0;
    if (failed)
        fprintf(stderr, "callia: can't ask for %s: %s\n", NAME, failed->message ? failed->message : failed->name);
    else if (sd_bus_message_read_basic(m, 'u', &result) > 0 && result == 2)
        fprintf(stderr, "callia: another notification server runs; callia takes over when it quits\n");
    return 0;
}

static void bus_close(void)
{
    n.bus = sd_bus_flush_close_unref(n.bus);
    if (n.owner) {
        n.owner = false;
        changed();
    }
}

static bool bus_open(void)
{
    if (sd_bus_open_user(&n.bus) < 0)
        return false;
    if (sd_bus_add_object_vtable(n.bus, NULL, PATH, NAME, notify_vtable, NULL) < 0 ||
        sd_bus_add_object_vtable(n.bus, NULL, DESK_PATH, DESK_INTERFACE, desk_vtable, NULL) < 0 ||
        sd_bus_match_signal_async(n.bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                  "org.freedesktop.DBus", "NameAcquired", name_acquired, NULL, NULL) < 0 ||
        sd_bus_match_signal_async(n.bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                  "org.freedesktop.DBus", "NameLost", name_acquired, NULL, NULL) < 0 ||
        sd_bus_request_name_async(n.bus, NULL, NAME, SD_BUS_NAME_QUEUE, name_reply, NULL) < 0)
        return false;
    return true;
}

void notifications_start(void)
{
    state_load();
    n.retry = 0;
}

void notifications_stop(void)
{
    while (n.count) {
        struct note *note = n.notes[--n.count];
        emit_closed(note->id, CLOSE_UNDEFINED);
        note_free(note);
    }
    while (n.history_count) {
        struct note *note = n.history[--n.history_count];
        if (!note->closed_sent)
            emit_closed(note->id, CLOSE_UNDEFINED);
        note_free(note);
    }
    free(n.notes);
    free(n.history);
    n.notes = n.history = NULL;
    n.capacity = n.history_capacity = 0;
    bus_close();
}

void notifications_pollfd(struct pollfd *fd)
{
    int events = n.bus ? sd_bus_get_events(n.bus) : -1;
    int bus_fd = n.bus ? sd_bus_get_fd(n.bus) : -1;
    *fd = (struct pollfd){bus_fd >= 0 && events >= 0 ? bus_fd : -1, (short)(events > 0 ? events : 0), 0};
}

double notifications_deadline(void)
{
    if (callia_app) /* The shell's: an app never serves notifications. */
        return -1;
    double soonest = -1;
    if (!n.bus) {
        soonest = n.retry;
    } else {
        uint64_t timeout;
        if (sd_bus_get_timeout(n.bus, &timeout) >= 0 && timeout != UINT64_MAX)
            soonest = (double)timeout / 1e6;
    }
    for (size_t i = 0; !n.held && i < n.count; ++i) {
        const struct note *note = n.notes[i];
        if (note->shown && note->timed && (soonest < 0 || note->deadline < soonest))
            soonest = note->deadline;
    }
    return soonest;
}

void notifications_dispatch(double now)
{
    if (callia_app || callia_greeter)
        return;
    if (!n.bus && now >= n.retry && !bus_open()) {
        bus_close();
        n.retry = now + RETRY_SECONDS;
    }
    for (int turn = 0; n.bus && turn < 64; ++turn) {
        int r = sd_bus_process(n.bus, NULL);
        if (r < 0) {
            bus_close();
            n.retry = now + RETRY_SECONDS;
        }
        if (r <= 0)
            break;
    }
    if (n.held)
        return;
    bool closed = false;
    for (size_t i = 0; i < n.count;) {
        struct note *note = n.notes[i];
        if (note->shown && note->timed && note->deadline <= now) {
            note_close(note, CLOSE_EXPIRED);
            closed = true;
        } else {
            ++i;
        }
    }
    if (closed) {
        promote();
        changed();
    }
}

/* Lua */

static const char *const urgency_names[] = {"low", "normal", "critical"};

static void push_note(lua_State *L, const struct note *note)
{
    lua_createtable(L, 0, 16);
    lua_pushinteger(L, note->id);
    lua_setfield(L, -2, "id");
    lua_pushstring(L, note->app);
    lua_setfield(L, -2, "app");
    lua_pushstring(L, note->summary);
    lua_setfield(L, -2, "summary");
    lua_pushstring(L, note->body);
    lua_setfield(L, -2, "body");
    if (note->image) {
        lua_pushstring(L, note->image);
        lua_setfield(L, -2, "image");
    }
    if (note->icon) {
        lua_pushstring(L, note->icon);
        lua_setfield(L, -2, "icon");
    }
    if (note->desktop) {
        lua_pushstring(L, note->desktop);
        lua_setfield(L, -2, "desktop");
    }
    if (note->category) {
        lua_pushstring(L, note->category);
        lua_setfield(L, -2, "category");
    }
    lua_pushstring(L, urgency_names[note->urgency]);
    lua_setfield(L, -2, "urgency");
    lua_createtable(L, note->action_count, 0);
    for (int i = 0; i < note->action_count; ++i) {
        lua_createtable(L, 0, 2);
        lua_pushstring(L, note->actions[i].key);
        lua_setfield(L, -2, "key");
        lua_pushstring(L, note->actions[i].label);
        lua_setfield(L, -2, "label");
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "actions");
    lua_pushboolean(L, note->has_default);
    lua_setfield(L, -2, "default");
    lua_pushboolean(L, note->resident);
    lua_setfield(L, -2, "resident");
    lua_pushinteger(L, note->received);
    lua_setfield(L, -2, "time");
    lua_pushboolean(L, note->unread);
    lua_setfield(L, -2, "unread");
    lua_pushboolean(L, !note->closed_sent);
    lua_setfield(L, -2, "open");
}

/* notifications.popups(): the cards on screen, newest first. */
static int notifications_popups(lua_State *L)
{
    script_reads(L, WATCH_NOTIFICATIONS);
    struct note *shown[64];
    size_t count = 0;
    for (size_t i = 0; i < n.count && count < 64; ++i)
        if (n.notes[i]->shown)
            shown[count++] = n.notes[i];
    for (size_t i = 1; i < count; ++i)
        for (size_t j = i; j > 0 && shown[j - 1]->seq < shown[j]->seq; --j) {
            struct note *t = shown[j];
            shown[j] = shown[j - 1];
            shown[j - 1] = t;
        }
    lua_createtable(L, (int)count, 0);
    for (size_t i = 0; i < count; ++i) {
        push_note(L, shown[i]);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

/* notifications.history(): newest first. */
static int notifications_history(lua_State *L)
{
    script_reads(L, WATCH_NOTIFICATIONS);
    lua_createtable(L, (int)n.history_count, 0);
    for (size_t i = 0; i < n.history_count; ++i) {
        push_note(L, n.history[n.history_count - 1 - i]);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

static uint32_t check_id(lua_State *L, int index)
{
    lua_Integer id = luaL_checkinteger(L, index);
    return id > 0 && id <= UINT32_MAX ? (uint32_t)id : 0;
}

/* notifications.dismiss(id): a card closes into history, read, or a
   history entry is removed. */
static int notifications_dismiss(lua_State *L)
{
    script_no_binding(L, "notifications.dismiss()");
    uint32_t id = check_id(L, 1);
    struct note *note = note_find(id), *kept = note ? NULL : history_find(id);
    if (note) {
        note_close(note, CLOSE_DISMISSED);
        promote();
    } else if (kept) {
        history_remove(kept, CLOSE_DISMISSED);
    }
    if (note || kept)
        changed();
    return 0;
}

/* notifications.dismiss_all(): every card on screen. */
static int notifications_dismiss_all(lua_State *L)
{
    script_no_binding(L, "notifications.dismiss_all()");
    for (size_t i = 0; i < n.count;) {
        if (n.notes[i]->shown)
            note_close(n.notes[i], CLOSE_DISMISSED);
        else
            ++i;
    }
    promote();
    changed();
    return 0;
}

/* notifications.invoke(id, key): run an action (key, or the default one)
   if the sender still listens; the card or entry goes, unless resident. */
static int notifications_invoke(lua_State *L)
{
    script_no_binding(L, "notifications.invoke()");
    uint32_t id = check_id(L, 1);
    const char *key = luaL_optstring(L, 2, "default");
    struct note *note = note_find(id), *kept = note ? NULL : history_find(id);
    struct note *target = note ? note : kept;
    if (!target || target->closed_sent)
        return 0;
    bool known = strcmp(key, "default") == 0 ? target->has_default : false;
    for (int i = 0; i < target->action_count; ++i)
        known |= strcmp(target->actions[i].key, key) == 0;
    if (!known)
        return luaL_error(L, "notification %d has no action %s", (int)id, key);
    /* An internal one's callback runs last: it may post another card. */
    void (*on_action)(const char *, const char *) = target->on_action;
    char *action = on_action ? strdup(key) : NULL, *tag = on_action && target->tag ? strdup(target->tag) : NULL;
    if (!on_action && n.bus)
        sd_bus_emit_signal(n.bus, PATH, NAME, "ActionInvoked", "us", id, key);
    if (note && !note->resident) {
        note_close(note, CLOSE_INVOKED);
        promote();
    } else if (kept) {
        history_remove(kept, CLOSE_INVOKED);
    }
    changed();
    if (on_action && action)
        on_action(action, tag);
    free(action);
    free(tag);
    return 0;
}

static int notifications_clear(lua_State *L)
{
    script_no_binding(L, "notifications.clear()");
    history_clear();
    changed();
    return 0;
}

static int notifications_set_dnd(lua_State *L)
{
    script_no_binding(L, "notifications.set_dnd()");
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    set_dnd(lua_toboolean(L, 1));
    return 0;
}

static int notifications_toggle_dnd(lua_State *L)
{
    script_no_binding(L, "notifications.toggle_dnd()");
    set_dnd(!n.dnd);
    return 0;
}

/* notifications.hold(b): the pointer over the cards holds their timers;
   letting go gives each what it had left and a second more. */
static int notifications_hold(lua_State *L)
{
    script_no_binding(L, "notifications.hold()");
    hold(lua_toboolean(L, 1));
    return 0;
}

/* notifications.set_viewing(b): the history is on screen; what's in it is
   read, and what comes in meanwhile too. */
static int notifications_set_viewing(lua_State *L)
{
    script_no_binding(L, "notifications.set_viewing()");
    n.viewing = lua_toboolean(L, 1);
    if (n.viewing) {
        for (size_t i = 0; i < n.history_count; ++i)
            n.history[i]->unread = false;
        unread_sync();
    }
    changed();
    return 0;
}

/* notifications.setup { timeout = 6, max_visible = 4, history = 100 } */
static int notifications_setup(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    if (lua_getfield(L, 1, "timeout") != LUA_TNIL) {
        double seconds = luaL_checknumber(L, -1);
        luaL_argcheck(L, seconds >= 0.5 && seconds <= 600, 1, "timeout is from 0.5 to 600 seconds");
        n.timeout = seconds;
    }
    if (lua_getfield(L, 1, "max_visible") != LUA_TNIL) {
        lua_Integer count = luaL_checkinteger(L, -1);
        luaL_argcheck(L, count >= 1 && count <= 20, 1, "max_visible is from 1 to 20");
        n.max_visible = (int)count;
    }
    if (lua_getfield(L, 1, "history") != LUA_TNIL) {
        lua_Integer count = luaL_checkinteger(L, -1);
        luaL_argcheck(L, count >= 0 && count <= 1000, 1, "history is from 0 to 1000");
        n.history_size = (int)count;
    }
    lua_pop(L, 3);
    promote();
    history_trim();
    unread_sync();
    changed();
    return 0;
}

/* notifications.open_link(url): http, https and mailto, with xdg-open. */
static int notifications_open_link(lua_State *L)
{
    script_no_binding(L, "notifications.open_link()");
    const char *url = luaL_checkstring(L, 1);
    if (strncasecmp(url, "http://", 7) != 0 && strncasecmp(url, "https://", 8) != 0 &&
        strncasecmp(url, "mailto:", 7) != 0)
        return luaL_error(L, "only http, https and mailto links open, not %s", url);
    pid_t pid = fork();
    if (pid < 0)
        return luaL_error(L, "can't start xdg-open: %s", strerror(errno));
    if (pid == 0) {
        if (fork() != 0)
            _exit(0);
        setsid();
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
            if (null > 2)
                close(null);
        }
        execlp("xdg-open", "xdg-open", url, (char *)NULL);
        _exit(127);
    }
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
    }
    return 0;
}

/* notifications.present, .dnd, .unread, .count (cards on screen), .waiting, .viewing */
static int notifications_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_NOTIFICATIONS);
    if (strcmp(key, "present") == 0)
        lua_pushboolean(L, n.owner);
    else if (strcmp(key, "dnd") == 0)
        lua_pushboolean(L, n.dnd);
    else if (strcmp(key, "unread") == 0)
        lua_pushinteger(L, n.unread);
    else if (strcmp(key, "count") == 0)
        lua_pushinteger(L, (lua_Integer)shown_count());
    else if (strcmp(key, "waiting") == 0)
        lua_pushinteger(L, (lua_Integer)(n.count - shown_count()));
    else if (strcmp(key, "viewing") == 0)
        lua_pushboolean(L, n.viewing);
    else
        return luaL_error(L, "notifications has present, dnd, unread, count, waiting and viewing, not %s", key);
    return 1;
}

void notifications_lua(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"popups", notifications_popups},     {"history", notifications_history},
        {"dismiss", notifications_dismiss},   {"dismiss_all", notifications_dismiss_all},
        {"invoke", notifications_invoke},     {"clear", notifications_clear},
        {"set_dnd", notifications_set_dnd},   {"toggle_dnd", notifications_toggle_dnd},
        {"hold", notifications_hold},         {"set_viewing", notifications_set_viewing},
        {"setup", notifications_setup},       {"open_link", notifications_open_link},
        {NULL, NULL},
    };
    lua_newtable(L);
    luaL_setfuncs(L, functions, 0);
    lua_newtable(L);
    lua_pushcfunction(L, notifications_index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "notifications");
}
