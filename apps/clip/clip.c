/* clip: keeps the clipboard alive after the app that copied quits, and keeps
   a history of what was copied, served on the session bus as org.desk.Clip.

   One poll loop, no threads: the Wayland connection (ext-data-control-v1,
   which sees and sets the selection without focus), the bus, and one pipe
   per type being read from a new copy. Each paste of clip's own copy is
   written by a child process, so a slow reader never holds the loop up. */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>
#include <wayland-client.h>

#include "clip.h"
#include "desk.h"
#include "ext-data-control-v1-client-protocol.h"

static void warn(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    fputs("clip: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
}

static double now_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* Entries */

typedef struct {
    char *mime;
    char *data; /* NULL while it's only on disk. */
    size_t size;
} Part;

typedef struct {
    uint32_t id;      /* 0 for a copy that isn't in the history. */
    int64_t time;     /* When it was copied, Unix seconds. */
    uint64_t hash;    /* Over the main part, for duplicates. */
    int count;
    Part parts[CLIP_MAX_PARTS]; /* The main one first. */
    char *preview;
} Entry;

static void entry_free(Entry *entry)
{
    if (!entry)
        return;
    for (int i = 0; i < entry->count; ++i) {
        free(entry->parts[i].mime);
        free(entry->parts[i].data);
    }
    free(entry->preview);
    free(entry);
}

static size_t entry_bytes(const Entry *entry)
{
    size_t total = 0;
    for (int i = 0; i < entry->count; ++i)
        total += entry->parts[i].size;
    return total;
}

static uint64_t hash_bytes(uint64_t hash, const void *data, size_t size)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < size; ++i) {
        hash ^= p[i];
        hash *= 1099511628211u;
    }
    return hash;
}

/* Types */

/* Text, best first: what's kept is the first one offered, and clip offers
   it back under every one of these names. */
static const char *const text_types[] = {"text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "STRING", "TEXT"};
#define TEXT_TYPES (sizeof text_types / sizeof *text_types)
/* Kept beside the main type when offered, in this order of importance. */
static const char *const extra_types[] = {"x-special/gnome-copied-files", "text/uri-list", "text/html"};
#define EXTRA_TYPES (sizeof extra_types / sizeof *extra_types)
/* An offer carrying it is a password manager's: not read, not kept. */
static const char password_hint[] = "x-kde-passwordManagerHint";

static bool is_text_type(const char *mime)
{
    for (size_t i = 0; i < TEXT_TYPES; ++i) {
        if (strcmp(mime, text_types[i]) == 0)
            return true;
    }
    return false;
}

static bool is_image_type(const char *mime)
{
    return strncmp(mime, "image/", 6) == 0;
}

/* Which of mimes to read, main first. Return how many went into chosen. */
static int choose_types(char *const *mimes, int count, const char **chosen)
{
    int n = 0;
    const char *text = NULL, *image = NULL;
    for (size_t t = 0; t < TEXT_TYPES && !text; ++t) {
        for (int i = 0; i < count; ++i) {
            if (strcmp(mimes[i], text_types[t]) == 0) {
                text = mimes[i];
                break;
            }
        }
    }
    for (int i = 0; i < count && !image; ++i) {
        if (strcmp(mimes[i], "image/png") == 0)
            image = mimes[i];
    }
    for (int i = 0; i < count && !image; ++i) {
        if (is_image_type(mimes[i]))
            image = mimes[i];
    }
    if (text)
        chosen[n++] = text;
    if (image)
        chosen[n++] = image;
    for (size_t t = 0; t < EXTRA_TYPES; ++t) {
        for (int i = 0; i < count; ++i) {
            if (strcmp(mimes[i], extra_types[t]) == 0 && n < CLIP_MAX_PARTS) {
                chosen[n++] = mimes[i];
                break;
            }
        }
    }
    /* Files' copies keep their list of files first: it's what a paste in
       files wants, and the text is only its paths. */
    for (int i = 1; i < n; ++i) {
        if (strcmp(chosen[i], "x-special/gnome-copied-files") == 0 && !image) {
            const char *files = chosen[i];
            memmove(chosen + 1, chosen, sizeof *chosen * (size_t)i);
            chosen[0] = files;
            break;
        }
    }
    return n;
}

/* Previews */

/* Append s to the buffer, as far as max characters (UTF-8 aware). */
static void preview_add(char *out, size_t *length, size_t *chars, const char *s, size_t n)
{
    for (size_t i = 0; i < n && *chars < CLIP_PREVIEW_CHARS;) {
        unsigned char c = (unsigned char)s[i];
        size_t width = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + width > n)
            break;
        memcpy(out + *length, s + i, width);
        *length += width;
        ++*chars;
        i += width;
    }
}

/* The first non-blank line, its whitespace collapsed, and how many lines
   there are after it when there are more. */
static char *text_preview(const char *data, size_t size)
{
    char *out = malloc(CLIP_PREVIEW_CHARS * 4 + 64);
    if (!out)
        return NULL;
    size_t length = 0, chars = 0, i = 0;
    while (i < size && (data[i] == ' ' || data[i] == '\t' || data[i] == '\n' || data[i] == '\r'))
        ++i;
    bool space = false;
    for (; i < size && data[i] != '\n' && chars < CLIP_PREVIEW_CHARS; ++i) {
        char c = data[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f') {
            space = true;
            continue;
        }
        if ((unsigned char)c < 0x20 || c == 0x7f)
            continue;
        if (space && length)
            preview_add(out, &length, &chars, " ", 1);
        space = false;
        size_t start = i;
        while (i + 1 < size && ((unsigned char)data[i + 1] & 0xc0) == 0x80)
            ++i;
        preview_add(out, &length, &chars, data + start, i - start + 1);
    }
    size_t lines = 0;
    bool content = false;
    for (size_t j = 0; j < size; ++j) {
        if (data[j] == '\n') {
            if (content)
                ++lines;
            content = false;
        } else if (data[j] != ' ' && data[j] != '\t' && data[j] != '\r') {
            content = true;
        }
    }
    if (content)
        ++lines;
    if (lines > 1)
        length += (size_t)sprintf(out + length, " ⏎ %zu lines", lines);
    out[length] = 0;
    return out;
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* A list of file: URIs (one a line, or after files' "copy"/"cut" line) as
   their names: "notes.txt", or "3 files: a, b, c". */
static char *files_preview(const char *data, size_t size)
{
    char *out = malloc(CLIP_PREVIEW_CHARS * 4 + 64);
    char names[CLIP_PREVIEW_CHARS * 4 + 8];
    if (!out)
        return NULL;
    size_t length = 0, chars = 0;
    int count = 0;
    for (size_t i = 0; i < size;) {
        size_t end = i;
        while (end < size && data[end] != '\n' && data[end] != '\r')
            ++end;
        const char *line = data + i;
        size_t n = end - i;
        i = end + 1;
        if (n < 7 || strncmp(line, "file://", 7) != 0)
            continue;
        const char *name = line + n;
        while (name > line && name[-1] != '/')
            --name;
        size_t name_length = (size_t)(line + n - name), decoded = 0;
        char buffer[512];
        for (size_t j = 0; j < name_length && decoded < sizeof buffer - 1; ++j) {
            int high, low;
            if (name[j] == '%' && j + 2 < name_length && (high = hex_digit(name[j + 1])) >= 0 &&
                (low = hex_digit(name[j + 2])) >= 0) {
                buffer[decoded++] = (char)(high * 16 + low);
                j += 2;
            } else {
                buffer[decoded++] = name[j];
            }
        }
        if (count++)
            preview_add(names, &length, &chars, ", ", 2);
        preview_add(names, &length, &chars, buffer, decoded);
    }
    names[length] = 0;
    if (count > 1)
        snprintf(out, CLIP_PREVIEW_CHARS * 4 + 64, "%d files: %s", count, names);
    else
        snprintf(out, CLIP_PREVIEW_CHARS * 4 + 64, "%s", count ? names : "files");
    return out;
}

/* "image PNG 1920×1080" (a PNG's size from its header), or "image JPEG". */
static char *image_preview(const char *mime, const char *data, size_t size)
{
    char kind[32];
    size_t n = 0;
    for (const char *c = mime + 6; *c && *c != ';' && n < sizeof kind - 1; ++c)
        kind[n++] = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
    kind[n] = 0;
    char *out = malloc(96);
    if (!out)
        return NULL;
    const unsigned char *p = (const unsigned char *)data;
    if (strcmp(mime, "image/png") == 0 && size >= 24 && memcmp(p + 12, "IHDR", 4) == 0) {
        uint32_t w = (uint32_t)p[16] << 24 | (uint32_t)p[17] << 16 | (uint32_t)p[18] << 8 | p[19];
        uint32_t h = (uint32_t)p[20] << 24 | (uint32_t)p[21] << 16 | (uint32_t)p[22] << 8 | p[23];
        snprintf(out, 96, "image %s %u×%u", kind, w, h);
    } else {
        snprintf(out, 96, "image %s", kind);
    }
    return out;
}

/* The preview from the main part, which must be in memory. */
static char *entry_preview(const Entry *entry)
{
    const Part *main = &entry->parts[0];
    if (strcmp(main->mime, "x-special/gnome-copied-files") == 0 || strcmp(main->mime, "text/uri-list") == 0)
        return files_preview(main->data, main->size);
    if (is_image_type(main->mime))
        return image_preview(main->mime, main->data, main->size);
    if (strcmp(main->mime, "text/html") == 0)
        return text_preview(main->data, main->size); /* Rare: html alone. */
    return text_preview(main->data, main->size);
}

/* The daemon */

/* An offer the compositor described: its types, until a selection event
   names it (or doesn't). */
struct offer {
    struct ext_data_control_offer_v1 *proxy;
    char **mimes;
    int count;
    struct offer *next;
};

/* A copy being read: one pipe per kept type. */
struct pending {
    const char *mime; /* The offer's string. */
    int fd;
    char *data;
    size_t size, capacity;
    bool done;
};

struct reading {
    struct offer *offer;
    int count;
    struct pending parts[CLIP_MAX_PARTS];
    double deadline;
};

static struct {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct ext_data_control_manager_v1 *manager;
    struct ext_data_control_device_v1 *device;
    struct ext_data_control_source_v1 *source; /* clip's own, while it holds the selection. */
    struct offer *offers;
    struct reading *reading;
    bool have_selection;  /* The first selection event came. */
    bool empty;           /* The selection is empty now. */

    Entry *current;       /* What clip keeps alive, in memory. */
    Entry *serving;       /* What clip's source offers (current, or a pick). */

    Entry **history;      /* Newest first; data on disk. */
    size_t history_count;
    uint32_t next_id;
    char *dir;            /* $XDG_STATE_HOME/clip */

    sd_bus *bus;
    bool running;
} clip;

static void history_save(void);
static void changed(void);

/* Serving */

static const Part *serving_part(const char *mime)
{
    const Entry *entry = clip.serving;
    if (!entry)
        return NULL;
    for (int i = 0; i < entry->count; ++i) {
        if (strcmp(entry->parts[i].mime, mime) == 0)
            return &entry->parts[i];
    }
    if (is_text_type(mime)) {
        for (int i = 0; i < entry->count; ++i) {
            if (is_text_type(entry->parts[i].mime))
                return &entry->parts[i];
        }
    }
    return NULL;
}

static void source_send(void *data, struct ext_data_control_source_v1 *source, const char *mime, int32_t fd)
{
    (void)data, (void)source;
    const Part *part = serving_part(mime);
    /* One process per paste: a reader that stalls holds up only it.
       SIGCHLD is ignored, so they're reaped as they end. */
    if (part && part->data && fork() == 0) {
        const char *at = part->data;
        size_t left = part->size;
        while (left > 0) {
            ssize_t written = write(fd, at, left);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                _exit(1);
            at += written;
            left -= (size_t)written;
        }
        _exit(0);
    }
    close(fd);
}

static void source_cancelled(void *data, struct ext_data_control_source_v1 *source)
{
    (void)data;
    ext_data_control_source_v1_destroy(source);
    if (clip.source == source)
        clip.source = NULL;
}

static const struct ext_data_control_source_v1_listener source_listener = {
    .send = source_send,
    .cancelled = source_cancelled,
};

/* Offer entry (in memory) as the selection. */
static void serve(Entry *entry)
{
    if (!entry || !entry->count)
        return;
    clip.serving = entry;
    struct ext_data_control_source_v1 *source = ext_data_control_manager_v1_create_data_source(clip.manager);
    ext_data_control_source_v1_add_listener(source, &source_listener, NULL);
    bool text = false;
    for (int i = 0; i < entry->count; ++i) {
        if (is_text_type(entry->parts[i].mime))
            text = true;
        else
            ext_data_control_source_v1_offer(source, entry->parts[i].mime);
    }
    if (text) {
        for (size_t i = 0; i < TEXT_TYPES; ++i)
            ext_data_control_source_v1_offer(source, text_types[i]);
    }
    if (clip.source)
        ext_data_control_source_v1_destroy(clip.source);
    clip.source = source;
    ext_data_control_device_v1_set_selection(clip.device, source);
    clip.empty = false;
}

/* Reading */

static void offer_free(struct offer *offer)
{
    if (!offer)
        return;
    if (offer->proxy)
        ext_data_control_offer_v1_destroy(offer->proxy);
    for (int i = 0; i < offer->count; ++i)
        free(offer->mimes[i]);
    free(offer->mimes);
    free(offer);
}

/* Take offer out of the list of described ones. */
static struct offer *offer_take(struct ext_data_control_offer_v1 *proxy)
{
    for (struct offer **at = &clip.offers; *at; at = &(*at)->next) {
        if ((*at)->proxy == proxy) {
            struct offer *offer = *at;
            *at = offer->next;
            offer->next = NULL;
            return offer;
        }
    }
    return NULL;
}

static void reading_free(struct reading *reading)
{
    if (!reading)
        return;
    for (int i = 0; i < reading->count; ++i) {
        if (reading->parts[i].fd >= 0)
            close(reading->parts[i].fd);
        free(reading->parts[i].data);
    }
    offer_free(reading->offer);
    free(reading);
}

static int entry_index(uint32_t id)
{
    for (size_t i = 0; i < clip.history_count; ++i) {
        if (clip.history[i]->id == id)
            return (int)i;
    }
    return -1;
}

static char *part_path(uint32_t id, int part)
{
    char *path = NULL;
    if (asprintf(&path, "%s/%u.%d", clip.dir, id, part) < 0)
        return NULL;
    return path;
}

static void entry_remove_files(const Entry *entry)
{
    for (int i = 0; i < entry->count; ++i) {
        char *path = part_path(entry->id, i);
        if (path)
            unlink(path);
        free(path);
    }
}

/* Read an entry's data from disk. Return false when a part is missing. */
static bool entry_load(Entry *entry)
{
    for (int i = 0; i < entry->count; ++i) {
        Part *part = &entry->parts[i];
        if (part->data)
            continue;
        char *path = part_path(entry->id, i);
        FILE *file = path ? fopen(path, "rb") : NULL;
        free(path);
        if (!file)
            return false;
        part->data = malloc(part->size ? part->size : 1);
        bool ok = part->data && fread(part->data, 1, part->size, file) == part->size;
        fclose(file);
        if (!ok) {
            free(part->data);
            part->data = NULL;
            return false;
        }
    }
    return true;
}

static void entry_unload(Entry *entry)
{
    for (int i = 0; i < entry->count; ++i) {
        free(entry->parts[i].data);
        entry->parts[i].data = NULL;
    }
}

static Entry *entry_copy(const Entry *entry)
{
    Entry *copy = calloc(1, sizeof *copy);
    if (!copy)
        return NULL;
    copy->id = entry->id, copy->time = entry->time, copy->hash = entry->hash;
    copy->preview = entry->preview ? strdup(entry->preview) : NULL;
    for (int i = 0; i < entry->count; ++i) {
        const Part *from = &entry->parts[i];
        Part *to = &copy->parts[i];
        to->mime = strdup(from->mime);
        to->size = from->size;
        to->data = malloc(from->size ? from->size : 1);
        copy->count = i + 1;
        if (!to->mime || !to->data || !from->data) {
            entry_free(copy);
            return NULL;
        }
        memcpy(to->data, from->data, from->size);
    }
    return copy;
}

/* Drop the oldest past the limits, and ones too old. */
static void history_trim(void)
{
    int64_t oldest = (int64_t)time(NULL) - (int64_t)CLIP_HISTORY_DAYS * 86400;
    size_t total = 0, keep = 0;
    for (size_t i = 0; i < clip.history_count; ++i) {
        Entry *entry = clip.history[i];
        size_t bytes = entry_bytes(entry);
        if (keep < CLIP_HISTORY_SIZE && total + bytes <= CLIP_HISTORY_BYTES && entry->time >= oldest) {
            total += bytes;
            clip.history[keep++] = entry;
        } else {
            entry_remove_files(entry);
            entry_free(entry);
        }
    }
    clip.history_count = keep;
}

/* Write an entry's parts to disk, private. */
static bool entry_write(const Entry *entry)
{
    for (int i = 0; i < entry->count; ++i) {
        char *path = part_path(entry->id, i);
        DeskAtomic atomic;
        if (!path || desk_atomic_open(&atomic, path, 0600) != 0) {
            free(path);
            return false;
        }
        free(path);
        bool ok = fwrite(entry->parts[i].data, 1, entry->parts[i].size, atomic.file) == entry->parts[i].size;
        if (!ok || desk_atomic_commit(&atomic, true) != 0) {
            desk_atomic_abort(&atomic);
            return false;
        }
        desk_atomic_abort(&atomic); /* Releases what's left after a commit. */
    }
    return true;
}

/* A new copy, read in full: what clip keeps alive, and the history's top. */
static void copy_done(Entry *entry)
{
    entry->hash = hash_bytes(hash_bytes(14695981039346656037u, entry->parts[0].mime, strlen(entry->parts[0].mime)),
                             entry->parts[0].data, entry->parts[0].size);
    entry->time = (int64_t)time(NULL);
    entry->preview = entry_preview(entry);
    entry_free(clip.current);
    clip.current = entry;
    /* The same copy again moves to the top. */
    for (size_t i = 0; i < clip.history_count; ++i) {
        if (clip.history[i]->hash == entry->hash) {
            Entry *again = clip.history[i];
            memmove(clip.history + 1, clip.history, sizeof *clip.history * i);
            clip.history[0] = again;
            again->time = entry->time;
            entry->id = again->id;
            history_save();
            changed();
            return;
        }
    }
    if (entry_bytes(entry) > CLIP_HISTORY_BYTES)
        return; /* Kept alive in memory, not stored. */
    Entry *stored = entry_copy(entry);
    if (!stored)
        return;
    stored->id = clip.next_id++;
    entry->id = stored->id;
    if (!entry_write(stored)) {
        warn("can't store a copy in %s: %s", clip.dir, strerror(errno));
        entry_remove_files(stored);
        entry_free(stored);
        entry->id = 0;
        return;
    }
    entry_unload(stored);
    Entry **grown = realloc(clip.history, sizeof *grown * (clip.history_count + 1));
    if (!grown) {
        entry_remove_files(stored);
        entry_free(stored);
        return;
    }
    clip.history = grown;
    memmove(clip.history + 1, clip.history, sizeof *clip.history * clip.history_count);
    clip.history[0] = stored;
    ++clip.history_count;
    history_trim();
    history_save();
    changed();
}

/* The reading ended: keep it when its main part arrived. */
static void reading_finish(void)
{
    struct reading *reading = clip.reading;
    clip.reading = NULL;
    Entry *entry = calloc(1, sizeof *entry);
    if (entry) {
        for (int i = 0; i < reading->count; ++i) {
            if (!reading->parts[i].done || (!reading->parts[i].size && i > 0))
                continue;
            Part *part = &entry->parts[entry->count];
            part->mime = strdup(reading->parts[i].mime);
            part->data = reading->parts[i].data;
            part->size = reading->parts[i].size;
            reading->parts[i].data = NULL;
            if (!part->data)
                part->data = calloc(1, 1);
            ++entry->count;
        }
    }
    bool kept = entry && entry->count && reading->parts[0].done && reading->parts[0].size > 0 &&
                strcmp(entry->parts[0].mime, reading->parts[0].mime) == 0;
    reading_free(reading);
    if (kept)
        copy_done(entry);
    else
        entry_free(entry);
}

/* Start reading offer's kept types. */
static void reading_start(struct offer *offer)
{
    for (int i = 0; i < offer->count; ++i) {
        if (strcmp(offer->mimes[i], password_hint) == 0) {
            offer_free(offer); /* A password: not read, not kept, not stored. */
            return;
        }
    }
    const char *chosen[CLIP_MAX_PARTS];
    int count = choose_types(offer->mimes, offer->count, chosen);
    if (!count) {
        offer_free(offer);
        return;
    }
    struct reading *reading = calloc(1, sizeof *reading);
    if (!reading) {
        offer_free(offer);
        return;
    }
    reading->offer = offer;
    reading->deadline = now_seconds() + CLIP_READ_SECONDS;
    for (int i = 0; i < count; ++i) {
        int fds[2];
        reading->parts[i].fd = -1;
        reading->parts[i].mime = chosen[i];
        reading->count = i + 1;
        if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0)
            continue;
        ext_data_control_offer_v1_receive(offer->proxy, chosen[i], fds[1]);
        close(fds[1]);
        reading->parts[i].fd = fds[0];
    }
    clip.reading = reading;
}

/* Data from one pipe. */
static void reading_pipe(int index)
{
    struct reading *reading = clip.reading;
    struct pending *part = &reading->parts[index];
    for (;;) {
        if (part->capacity - part->size < 65536) {
            size_t capacity = part->capacity ? part->capacity * 2 : 65536;
            char *grown = realloc(part->data, capacity);
            if (!grown)
                goto failed;
            part->data = grown, part->capacity = capacity;
        }
        ssize_t n = read(part->fd, part->data + part->size, part->capacity - part->size);
        if (n > 0) {
            part->size += (size_t)n;
            if (part->size > CLIP_TYPE_BYTES)
                goto failed; /* Too big to keep. */
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EINTR))
            return;
        if (n < 0)
            goto failed;
        part->done = true; /* End of file. */
        close(part->fd);
        part->fd = -1;
        return;
    }
failed:
    close(part->fd);
    part->fd = -1;
    free(part->data);
    part->data = NULL;
    part->size = 0;
}

static bool reading_open(void)
{
    for (int i = 0; i < clip.reading->count; ++i) {
        if (clip.reading->parts[i].fd >= 0)
            return true;
    }
    return false;
}

/* The device */

static void offer_type(void *data, struct ext_data_control_offer_v1 *proxy, const char *mime)
{
    struct offer *offer = data;
    (void)proxy;
    char **grown = realloc(offer->mimes, sizeof *grown * (size_t)(offer->count + 1));
    if (!grown)
        return;
    offer->mimes = grown;
    if ((offer->mimes[offer->count] = strdup(mime)))
        ++offer->count;
}

static const struct ext_data_control_offer_v1_listener offer_listener = {.offer = offer_type};

static void device_data_offer(void *data, struct ext_data_control_device_v1 *device,
                              struct ext_data_control_offer_v1 *proxy)
{
    (void)data, (void)device;
    struct offer *offer = calloc(1, sizeof *offer);
    if (!offer) {
        ext_data_control_offer_v1_destroy(proxy);
        return;
    }
    offer->proxy = proxy;
    offer->next = clip.offers;
    clip.offers = offer;
    ext_data_control_offer_v1_add_listener(proxy, &offer_listener, offer);
}

static void device_selection(void *data, struct ext_data_control_device_v1 *device,
                             struct ext_data_control_offer_v1 *proxy)
{
    (void)data, (void)device;
    struct offer *offer = proxy ? offer_take(proxy) : NULL;
    clip.have_selection = true;
    if (proxy && clip.source) {
        /* clip's own: a client taking the selection cancels clip's source
           first, so while it lives the selection is clip's. */
        offer_free(offer);
        return;
    }
    if (clip.reading) { /* A newer copy: the last one's read is dropped. */
        reading_free(clip.reading);
        clip.reading = NULL;
    }
    if (!proxy) {
        /* Empty: its source quit or cleared it. clip offers what it kept. */
        clip.empty = true;
        if (clip.current)
            serve(clip.current);
        return;
    }
    clip.empty = false;
    if (offer)
        reading_start(offer);
    else
        ext_data_control_offer_v1_destroy(proxy);
}

static void device_primary_selection(void *data, struct ext_data_control_device_v1 *device,
                                     struct ext_data_control_offer_v1 *proxy)
{
    (void)data, (void)device;
    if (proxy)
        offer_free(offer_take(proxy)); /* Not kept: it changes on every drag. */
}

static void device_finished(void *data, struct ext_data_control_device_v1 *device)
{
    (void)data, (void)device;
    warn("the compositor ended clipboard access");
    clip.running = false;
}

static const struct ext_data_control_device_v1_listener device_listener = {
    .data_offer = device_data_offer,
    .selection = device_selection,
    .finished = device_finished,
    .primary_selection = device_primary_selection,
};

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                            uint32_t version)
{
    (void)data, (void)version;
    if (strcmp(interface, wl_seat_interface.name) == 0 && !clip.seat)
        clip.seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    else if (strcmp(interface, ext_data_control_manager_v1_interface.name) == 0)
        clip.manager = wl_registry_bind(registry, name, &ext_data_control_manager_v1_interface, 1);
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data, (void)registry, (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

/* The history on disk */

/* index: a first line "clip-history 1 NEXT_ID", then one line per entry,
   newest first: ID, time, hash (hex), the parts as MIME=SIZE separated by
   spaces (the last '=' splits, as a MIME type may hold one), and the
   preview, all separated by tabs. */
static char *index_path(void)
{
    char *path = NULL;
    if (asprintf(&path, "%s/index", clip.dir) < 0)
        return NULL;
    return path;
}

static void history_save(void)
{
    char *path = index_path();
    DeskAtomic atomic;
    if (!path || desk_atomic_open(&atomic, path, 0600) != 0) {
        warn("can't write the history's index in %s", clip.dir);
        free(path);
        return;
    }
    free(path);
    fprintf(atomic.file, "clip-history 1 %u\n", clip.next_id);
    for (size_t i = 0; i < clip.history_count; ++i) {
        const Entry *entry = clip.history[i];
        fprintf(atomic.file, "%u\t%lld\t%016llx\t", entry->id, (long long)entry->time, (unsigned long long)entry->hash);
        for (int p = 0; p < entry->count; ++p)
            fprintf(atomic.file, "%s%s=%zu", p ? " " : "", entry->parts[p].mime, entry->parts[p].size);
        fprintf(atomic.file, "\t%s\n", entry->preview ? entry->preview : "");
    }
    if (desk_atomic_commit(&atomic, true) != 0)
        warn("can't write the history's index in %s", clip.dir);
    desk_atomic_abort(&atomic);
}

/* One index line into an entry, or NULL when it's damaged. */
static Entry *index_line(char *line)
{
    char *fields[5];
    for (int i = 0; i < 5; ++i) {
        fields[i] = line;
        char *tab = i < 4 ? strchr(line, '\t') : NULL;
        if (i < 4 && !tab)
            return NULL;
        if (tab)
            *tab = 0, line = tab + 1;
    }
    Entry *entry = calloc(1, sizeof *entry);
    if (!entry)
        return NULL;
    char *end;
    entry->id = (uint32_t)strtoul(fields[0], &end, 10);
    entry->time = strtoll(fields[1], NULL, 10);
    entry->hash = strtoull(fields[2], NULL, 16);
    if (!entry->id || *end) {
        free(entry);
        return NULL;
    }
    char *save = NULL;
    for (char *token = strtok_r(fields[3], " ", &save); token && entry->count < CLIP_MAX_PARTS;
         token = strtok_r(NULL, " ", &save)) {
        char *equals = strrchr(token, '=');
        if (!equals)
            break;
        *equals = 0;
        entry->parts[entry->count].mime = strdup(token);
        entry->parts[entry->count].size = strtoull(equals + 1, NULL, 10);
        if (!entry->parts[entry->count].mime)
            break;
        ++entry->count;
    }
    size_t n = strlen(fields[4]);
    if (n && fields[4][n - 1] == '\n')
        fields[4][n - 1] = 0;
    entry->preview = strdup(fields[4]);
    if (!entry->count) {
        entry_free(entry);
        return NULL;
    }
    return entry;
}

static void history_load(void)
{
    clip.next_id = 1;
    char *path = index_path();
    FILE *file = path ? fopen(path, "r") : NULL;
    if (!file) {
        free(path);
        return;
    }
    char *line = NULL;
    size_t capacity = 0;
    bool damaged = getline(&line, &capacity, file) < 0 || sscanf(line, "clip-history 1 %u", &clip.next_id) != 1;
    while (!damaged && getline(&line, &capacity, file) > 0) {
        Entry *entry = index_line(line);
        Entry **grown = entry ? realloc(clip.history, sizeof *grown * (clip.history_count + 1)) : NULL;
        if (!grown) {
            entry_free(entry);
            damaged = true;
            break;
        }
        clip.history = grown;
        clip.history[clip.history_count++] = entry;
        if (entry->id >= clip.next_id)
            clip.next_id = entry->id + 1;
    }
    free(line);
    fclose(file);
    if (damaged) {
        /* Start empty, keeping the old index to look at. */
        char *bad = NULL;
        if (asprintf(&bad, "%s/index.bad", clip.dir) >= 0)
            rename(path, bad);
        free(bad);
        warn("the history's index was damaged: starting a new one (the old one is index.bad)");
        for (size_t i = 0; i < clip.history_count; ++i)
            entry_free(clip.history[i]);
        clip.history_count = 0;
        if (!clip.next_id)
            clip.next_id = 1;
    }
    free(path);
    history_trim();
    /* The latest copy is what clip keeps alive. */
    if (clip.history_count && entry_load(clip.history[0])) {
        clip.current = entry_copy(clip.history[0]);
        entry_unload(clip.history[0]);
    }
}

/* The bus */

static void changed(void)
{
    if (clip.bus)
        sd_bus_emit_signal(clip.bus, CLIP_BUS_PATH, CLIP_BUS_NAME, "Changed", "");
}

static int method_list(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    uint32_t max;
    int r = sd_bus_message_read(message, "u", &max);
    if (r < 0)
        return r;
    sd_bus_message *reply;
    if ((r = sd_bus_message_new_method_return(message, &reply)) < 0)
        return r;
    sd_bus_message_open_container(reply, 'a', "(utss)");
    for (size_t i = 0; i < clip.history_count && (!max || i < max); ++i) {
        const Entry *entry = clip.history[i];
        sd_bus_message_append(reply, "(utss)", entry->id, (uint64_t)entry->time, entry->parts[0].mime,
                              entry->preview ? entry->preview : "");
    }
    sd_bus_message_close_container(reply);
    r = sd_bus_send(NULL, reply, NULL);
    sd_bus_message_unref(reply);
    return r;
}

static Entry *find_or_fail(sd_bus_message *message, sd_bus_error *error, uint32_t *id)
{
    if (sd_bus_message_read(message, "u", id) < 0)
        return NULL;
    int index = entry_index(*id);
    if (index < 0) {
        sd_bus_error_setf(error, "org.desk.Clip.Error.NoEntry", "no entry %u", *id);
        return NULL;
    }
    return clip.history[index];
}

static int method_get(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data;
    uint32_t id;
    Entry *entry = find_or_fail(message, error, &id);
    if (!entry)
        return sd_bus_error_is_set(error) ? -ENOENT : -EINVAL;
    if (!entry_load(entry)) {
        sd_bus_error_setf(error, "org.desk.Clip.Error.Missing", "entry %u's data is missing", id);
        return -EIO;
    }
    sd_bus_message *reply;
    int r = sd_bus_message_new_method_return(message, &reply);
    if (r >= 0) {
        r = sd_bus_message_append_array(reply, 'y', entry->parts[0].data, entry->parts[0].size);
        if (r >= 0)
            r = sd_bus_send(NULL, reply, NULL);
        sd_bus_message_unref(reply);
    }
    entry_unload(entry);
    return r;
}

static int method_copy(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data;
    uint32_t id;
    Entry *entry = find_or_fail(message, error, &id);
    if (!entry)
        return sd_bus_error_is_set(error) ? -ENOENT : -EINVAL;
    if (!entry_load(entry)) {
        sd_bus_error_setf(error, "org.desk.Clip.Error.Missing", "entry %u's data is missing", id);
        return -EIO;
    }
    Entry *copy = entry_copy(entry);
    entry_unload(entry);
    if (!copy)
        return -ENOMEM;
    /* A pick goes to the top, and is what clip keeps alive. */
    int index = entry_index(id);
    memmove(clip.history + 1, clip.history, sizeof *clip.history * (size_t)index);
    clip.history[0] = entry;
    entry->time = copy->time = (int64_t)time(NULL);
    entry_free(clip.current);
    clip.current = copy;
    serve(copy);
    history_save();
    changed();
    return sd_bus_reply_method_return(message, "");
}

static int method_delete(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data;
    uint32_t id;
    Entry *entry = find_or_fail(message, error, &id);
    if (!entry)
        return sd_bus_error_is_set(error) ? -ENOENT : -EINVAL;
    int index = entry_index(id);
    entry_remove_files(entry);
    entry_free(entry);
    memmove(clip.history + index, clip.history + index + 1, sizeof *clip.history * (clip.history_count - (size_t)index - 1));
    --clip.history_count;
    history_save();
    changed();
    return sd_bus_reply_method_return(message, "");
}

static int method_clear(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    for (size_t i = 0; i < clip.history_count; ++i) {
        entry_remove_files(clip.history[i]);
        entry_free(clip.history[i]);
    }
    clip.history_count = 0;
    history_save();
    changed();
    return sd_bus_reply_method_return(message, "");
}

static const sd_bus_vtable clip_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("List", "u", "a(utss)", method_list, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Get", "u", "ay", method_get, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Copy", "u", "", method_copy, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Delete", "u", "", method_delete, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Clear", "", "", method_clear, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("Changed", "", 0),
    SD_BUS_VTABLE_END,
};

/* The daemon's loop */

static int run_daemon(void)
{
    signal(SIGCHLD, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    const char *state = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");
    if (state && *state)
        asprintf(&clip.dir, "%s/clip", state);
    else if (home)
        asprintf(&clip.dir, "%s/.local/state/clip", home);
    if (!clip.dir) {
        warn("neither XDG_STATE_HOME nor HOME is set");
        return 1;
    }
    int r = desk_mkdirs(clip.dir, 0700);
    if (r != 0) {
        warn("can't make %s: %s", clip.dir, strerror(r));
        return 1;
    }
    chmod(clip.dir, 0700);

    if ((r = sd_bus_open_user(&clip.bus)) < 0) {
        warn("can't connect to the session bus: %s", strerror(-r));
        return 1;
    }
    if ((r = sd_bus_request_name(clip.bus, CLIP_BUS_NAME, 0)) < 0) {
        warn(r == -EEXIST ? "another clip is running" : "can't take the bus name: %s", strerror(-r));
        return 1;
    }
    sd_bus_add_object_vtable(clip.bus, NULL, CLIP_BUS_PATH, CLIP_BUS_NAME, clip_vtable, NULL);

    clip.display = wl_display_connect(NULL);
    if (!clip.display) {
        warn("can't connect to the Wayland display");
        return 1;
    }
    clip.registry = wl_display_get_registry(clip.display);
    wl_registry_add_listener(clip.registry, &registry_listener, NULL);
    wl_display_roundtrip(clip.display);
    if (!clip.manager || !clip.seat) {
        warn("the compositor lacks %s, which clip needs", !clip.manager ? "ext-data-control-v1" : "a seat");
        return 1;
    }
    history_load();
    clip.device = ext_data_control_manager_v1_get_data_device(clip.manager, clip.seat);
    ext_data_control_device_v1_add_listener(clip.device, &device_listener, NULL);

    clip.running = true;
    while (clip.running) {
        struct pollfd fds[2 + CLIP_MAX_PARTS];
        int map[2 + CLIP_MAX_PARTS];
        int n = 0;
        while (wl_display_prepare_read(clip.display) != 0)
            wl_display_dispatch_pending(clip.display);
        if (wl_display_flush(clip.display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(clip.display);
            break;
        }
        fds[n++] = (struct pollfd){.fd = wl_display_get_fd(clip.display), .events = POLLIN};
        fds[n++] = (struct pollfd){.fd = sd_bus_get_fd(clip.bus), .events = (short)sd_bus_get_events(clip.bus)};
        if (clip.reading) {
            for (int i = 0; i < clip.reading->count; ++i) {
                if (clip.reading->parts[i].fd >= 0) {
                    map[n] = i;
                    fds[n++] = (struct pollfd){.fd = clip.reading->parts[i].fd, .events = POLLIN};
                }
            }
        }
        int timeout = -1;
        uint64_t bus_usec;
        if (sd_bus_get_timeout(clip.bus, &bus_usec) >= 0 && bus_usec != UINT64_MAX) {
            struct timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            uint64_t now = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
            timeout = bus_usec > now ? (int)((bus_usec - now + 999) / 1000) : 0;
        }
        if (clip.reading) {
            int left = (int)((clip.reading->deadline - now_seconds()) * 1000) + 1;
            if (left < 0)
                left = 0;
            if (timeout < 0 || left < timeout)
                timeout = left;
        }
        if (poll(fds, (nfds_t)n, timeout) < 0 && errno != EINTR) {
            wl_display_cancel_read(clip.display);
            break;
        }
        if (fds[0].revents & POLLIN) {
            if (wl_display_read_events(clip.display) < 0)
                break;
        } else {
            wl_display_cancel_read(clip.display);
        }
        if (fds[0].revents & (POLLERR | POLLHUP))
            break;
        if (wl_display_dispatch_pending(clip.display) < 0)
            break;
        for (int i = 2; i < n && clip.reading; ++i) {
            if (fds[i].revents)
                reading_pipe(map[i]);
        }
        if (clip.reading && (!reading_open() || now_seconds() >= clip.reading->deadline)) {
            /* All in, or it stalled: what arrived in full is kept. */
            reading_finish();
        }
        while (sd_bus_process(clip.bus, NULL) > 0)
            ;
    }
    if (clip.running)
        warn("lost the Wayland display");
    return 1;
}

/* The commands */

static sd_bus *client_bus(void)
{
    sd_bus *bus = NULL;
    int r = sd_bus_open_user(&bus);
    if (r < 0) {
        warn("can't connect to the session bus: %s", strerror(-r));
        exit(1);
    }
    return bus;
}

static int call_failed(sd_bus_error *error, int r)
{
    if (sd_bus_error_has_name(error, SD_BUS_ERROR_SERVICE_UNKNOWN) ||
        sd_bus_error_has_name(error, SD_BUS_ERROR_NAME_HAS_NO_OWNER))
        warn("clip isn't running (start it with `clip`)");
    else
        warn("%s", error->message ? error->message : strerror(-r));
    sd_bus_error_free(error);
    return 1;
}

static bool parse_id(const char *text, uint32_t *id)
{
    char *end;
    unsigned long value = strtoul(text, &end, 10);
    if (!*text || *end || value == 0 || value > UINT32_MAX) {
        warn("%s isn't an entry's ID (clip list shows them)", text);
        return false;
    }
    *id = (uint32_t)value;
    return true;
}

static int command_list(int max)
{
    sd_bus *bus = client_bus();
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    int r = sd_bus_call_method(bus, CLIP_BUS_NAME, CLIP_BUS_PATH, CLIP_BUS_NAME, "List", &error, &reply, "u",
                               (uint32_t)max);
    if (r < 0)
        return call_failed(&error, r);
    sd_bus_message_enter_container(reply, 'a', "(utss)");
    uint32_t id;
    uint64_t when;
    const char *mime, *preview;
    int64_t now = (int64_t)time(NULL);
    while (sd_bus_message_read(reply, "(utss)", &id, &when, &mime, &preview) > 0) {
        int64_t age = now - (int64_t)when;
        char ago[32];
        if (age < 60)
            snprintf(ago, sizeof ago, "%llds", (long long)(age < 0 ? 0 : age));
        else if (age < 3600)
            snprintf(ago, sizeof ago, "%lldm", (long long)(age / 60));
        else if (age < 86400)
            snprintf(ago, sizeof ago, "%lldh", (long long)(age / 3600));
        else
            snprintf(ago, sizeof ago, "%lldd", (long long)(age / 86400));
        const char *kind = is_text_type(mime) ? "text" : is_image_type(mime) ? "image"
                           : strcmp(mime, "text/html") == 0 ? "html" : "files";
        printf("%u\t%s\t%s\t%s\n", id, ago, kind, preview);
    }
    sd_bus_message_unref(reply);
    sd_bus_flush_close_unref(bus);
    return 0;
}

static int command_get(uint32_t id)
{
    sd_bus *bus = client_bus();
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    int r = sd_bus_call_method(bus, CLIP_BUS_NAME, CLIP_BUS_PATH, CLIP_BUS_NAME, "Get", &error, &reply, "u", id);
    if (r < 0)
        return call_failed(&error, r);
    const void *data;
    size_t size;
    if (sd_bus_message_read_array(reply, 'y', &data, &size) < 0)
        return 1;
    bool ok = fwrite(data, 1, size, stdout) == size && fflush(stdout) == 0;
    sd_bus_message_unref(reply);
    sd_bus_flush_close_unref(bus);
    return ok ? 0 : 1;
}

static int command_simple(const char *method, uint32_t id, bool with_id)
{
    sd_bus *bus = client_bus();
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int r = with_id ? sd_bus_call_method(bus, CLIP_BUS_NAME, CLIP_BUS_PATH, CLIP_BUS_NAME, method, &error, NULL, "u", id)
                    : sd_bus_call_method(bus, CLIP_BUS_NAME, CLIP_BUS_PATH, CLIP_BUS_NAME, method, &error, NULL, "");
    if (r < 0)
        return call_failed(&error, r);
    sd_bus_flush_close_unref(bus);
    return 0;
}

static bool name_has_owner(sd_bus *bus)
{
    sd_bus_message *reply = NULL;
    int owned = 0;
    if (sd_bus_call_method(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                           "NameHasOwner", NULL, &reply, "s", CLIP_BUS_NAME) >= 0)
        sd_bus_message_read(reply, "b", &owned);
    sd_bus_message_unref(reply);
    return owned;
}

/* follow's lines: "changed N", N counting up, so a reader that keeps only
   the last line (callia's exec.watch) still sees each one as new. */
static unsigned changes;

static int on_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)message, (void)data, (void)error;
    printf("changed %u\n", ++changes);
    fflush(stdout);
    return 0;
}

static int on_owner(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name, *from, *to;
    if (sd_bus_message_read(message, "sss", &name, &from, &to) >= 0 && strcmp(name, CLIP_BUS_NAME) == 0 && !*to)
        exit(1); /* The daemon went: whoever runs follow starts it again. */
    return 0;
}

/* clip follow: make sure a daemon runs (starting one, apart from this
   process, when none does), then print "changed" now and on every change,
   for a picker to read again. Exits when the daemon goes. */
static int command_follow(void)
{
    sd_bus *bus = client_bus();
    sd_bus_match_signal(bus, NULL, CLIP_BUS_NAME, CLIP_BUS_PATH, CLIP_BUS_NAME, "Changed", on_changed, NULL);
    sd_bus_match_signal(bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                        "NameOwnerChanged", on_owner, NULL);
    if (!name_has_owner(bus)) {
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            if (fork() == 0) { /* Not this process's child: it outlives it. */
                int null = open("/dev/null", O_RDWR | O_CLOEXEC);
                if (null >= 0) {
                    dup2(null, 0);
                    dup2(null, 1);
                }
                execl("/proc/self/exe", "clip", (char *)NULL);
                _exit(127);
            }
            _exit(0);
        }
        if (pid > 0)
            waitpid(pid, NULL, 0);
        double until = now_seconds() + 3;
        while (!name_has_owner(bus)) {
            if (now_seconds() > until) {
                warn("the daemon didn't start");
                return 1;
            }
            usleep(50000);
        }
    }
    printf("changed %u\n", ++changes);
    fflush(stdout);
    for (;;) {
        int r = sd_bus_process(bus, NULL);
        if (r < 0) {
            warn("lost the session bus: %s", strerror(-r));
            return 1;
        }
        if (r == 0 && sd_bus_wait(bus, UINT64_MAX) < 0)
            return 1;
    }
}

static void usage(FILE *out)
{
    fputs("Usage: clip                    run the daemon\n"
          "       clip list [-n N]        entries newest first: ID, age, kind, a preview\n"
          "       clip get ID             write the entry to stdout\n"
          "       clip copy ID            put the entry on the clipboard\n"
          "       clip delete ID          remove one\n"
          "       clip clear              remove them all\n"
          "       clip follow             start the daemon if none runs; print \"changed N\" now and at\n"
          "                               every change, exiting when the daemon does\n"
          "       clip -v                 print the version\n"
          "\n"
          "Keeps the clipboard alive after the app that copied quits, and a history of\n"
          "what was copied in $XDG_STATE_HOME/clip. Passwords marked by their manager\n"
          "aren't kept.\n",
          out);
}

int main(int argc, char **argv)
{
    if (argc == 1)
        return run_daemon();
    const char *command = argv[1];
    if (strcmp(command, "-v") == 0 || strcmp(command, "--version") == 0) {
        puts("clip " CLIP_VERSION);
        return 0;
    }
    if (strcmp(command, "-h") == 0 || strcmp(command, "--help") == 0) {
        usage(stdout);
        return 0;
    }
    uint32_t id;
    if (strcmp(command, "list") == 0) {
        int max = 0;
        if (argc == 4 && strcmp(argv[2], "-n") == 0)
            max = atoi(argv[3]);
        else if (argc != 2) {
            usage(stderr);
            return 2;
        }
        return command_list(max < 0 ? 0 : max);
    }
    if (argc == 3 && (strcmp(command, "get") == 0 || strcmp(command, "copy") == 0 || strcmp(command, "delete") == 0)) {
        if (!parse_id(argv[2], &id))
            return 2;
        if (strcmp(command, "get") == 0)
            return command_get(id);
        return command_simple(strcmp(command, "copy") == 0 ? "Copy" : "Delete", id, true);
    }
    if (argc == 2 && strcmp(command, "clear") == 0)
        return command_simple("Clear", 0, false);
    if (argc == 2 && strcmp(command, "follow") == 0)
        return command_follow();
    usage(stderr);
    return 2;
}
