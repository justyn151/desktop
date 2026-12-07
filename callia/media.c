#define _GNU_SOURCE
#include "callia.h"

#include <math.h>
#include <stdarg.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <lauxlib.h>
#include <lua.h>
#include <systemd/sd-bus.h>

#include "desk.h"

/* Media: the players on the session bus (MPRIS, org.mpris.MediaPlayer2.*),
   the one playing (or last playing) shown, with its track, its cover and
   the cover's seed colour, and play, pause, next, previous and seek. The
   bus is opened again 3 s after it fails. */

#define MPRIS_PREFIX "org.mpris.MediaPlayer2."
#define MPRIS_PATH "/org/mpris/MediaPlayer2"
#define MPRIS_ROOT "org.mpris.MediaPlayer2"
#define MPRIS_PLAYER "org.mpris.MediaPlayer2.Player"
#define MAX_PLAYERS 16
#define RETRY_SECONDS 3.0

enum media_status { STATUS_STOPPED, STATUS_PAUSED, STATUS_PLAYING };

struct player {
    bool used;
    char name[128];    /* Its well-known name, org.mpris.MediaPlayer2.x. */
    char owner[64];    /* Its unique name, which its signals come from. */
    char identity[96];
    enum media_status status;
    char title[256], artist[256], album[256], art_url[1024], track[256];
    int64_t length;   /* µs; 0 unknown. */
    int64_t position; /* µs at position_at. */
    double position_at, rate;
    bool can_next, can_previous, can_play, can_pause, can_seek, can_control;
    double last_playing; /* When it last played: the most recent is shown. */
};

static struct {
    sd_bus *bus;
    double retry;
    struct player players[MAX_PLAYERS];
    /* The cover shown, decoded once: its path and seed. */
    char art_path[1024];
    uint32_t seed;
    bool has_seed;
    /* A cover on the web, fetched into the cache: the one asked for (not
       asked again), where it goes, and until when to look for it. */
    char fetching[1024], fetch_path[1024];
    double fetch_until;
} m;

#define COVERS_KEPT 200
#define FETCH_SECONDS 20.0

/* Players */

static struct player *by_name(const char *name)
{
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (m.players[i].used && strcmp(m.players[i].name, name) == 0)
            return &m.players[i];
    }
    return NULL;
}

static struct player *by_owner(const char *owner)
{
    for (int i = 0; owner && i < MAX_PLAYERS; ++i) {
        if (m.players[i].used && strcmp(m.players[i].owner, owner) == 0)
            return &m.players[i];
    }
    return NULL;
}

/* The player shown: playing before paused before stopped, the latest to
   play first among them. */
static struct player *active(void)
{
    struct player *best = NULL;
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        struct player *p = &m.players[i];
        if (!p->used || !p->identity[0])
            continue;
        if (!best || p->status > best->status ||
            (p->status == best->status && p->last_playing > best->last_playing))
            best = p;
    }
    return best;
}

static void copy_text(char *dest, size_t size, const char *text)
{
    snprintf(dest, size, "%s", text ? text : "");
}

/* Covers on the web are kept in $XDG_CACHE_HOME/callia/covers, by a hash
   of their address; past COVERS_KEPT the oldest go. */
static bool covers_dir(char *dir, size_t size)
{
    const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    int n = cache && cache[0] == '/' ? snprintf(dir, size, "%s/callia", cache)
            : home                   ? snprintf(dir, size, "%s/.cache/callia", home)
                                     : -1;
    if (n < 0 || (size_t)n >= size)
        return false;
    mkdir(dir, 0700);
    size_t used = strlen(dir);
    snprintf(dir + used, size - used, "/covers");
    return mkdir(dir, 0700) == 0 || errno == EEXIST;
}

static void covers_trim(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    int count = 0;
    char oldest[300] = "";
    time_t oldest_time = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, 0) < 0)
            continue;
        ++count;
        if (!oldest[0] || st.st_mtime < oldest_time) {
            snprintf(oldest, sizeof oldest, "%s", e->d_name);
            oldest_time = st.st_mtime;
        }
    }
    if (count > COVERS_KEPT && oldest[0])
        unlinkat(dirfd(d), oldest, 0);
    closedir(d);
}

/* A web cover's place in the cache; fetched (by curl, in the background)
   when it isn't there yet. False until it is. */
static bool cover_cached(const char *url, char *path, size_t size)
{
    char dir[900];
    if (!covers_dir(dir, sizeof dir))
        return false;
    uint64_t hash = 1469598103934665603ull;
    for (const char *c = url; *c; ++c)
        hash = (hash ^ (unsigned char)*c) * 1099511628211ull;
    snprintf(path, size, "%s/%016llx", dir, (unsigned long long)hash);
    if (access(path, R_OK) == 0)
        return true;
    if (strcmp(m.fetching, url) == 0)
        return false; /* Asked already. */
    copy_text(m.fetching, sizeof m.fetching, url);
    copy_text(m.fetch_path, sizeof m.fetch_path, path);
    m.fetch_until = now_seconds() + FETCH_SECONDS;
    covers_trim(dir);
    /* Twice forked, so nothing waits for it. */
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() != 0)
            _exit(0);
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0), dup2(null, 1), dup2(null, 2);
        }
        for (int fd = 3; fd < 1024; ++fd)
            close(fd);
        execlp("sh", "sh", "-c",
               "curl -sfL --proto =http,https --max-time 15 --max-filesize 8388608 -o \"$1.part\" \"$2\" "
               "&& mv -f \"$1.part\" \"$1\" || rm -f \"$1.part\"",
               "sh", path, url, (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
        }
    return false;
}

/* The cover's seed colour, when the shown player's cover is a local file
   (or one on the web, once fetched):
   decoded small, its colours counted in 4-bit buckets, scored as Material
   scores a wallpaper's. */
static void cover_update(void)
{
    const struct player *p = active();
    const char *url = p ? p->art_url : "";
    char path[1024] = "";
    if (strncmp(url, "file://", 7) == 0) {
        /* Percent-decoded. */
        size_t n = 0;
        for (const char *c = url + 7; *c && n < sizeof path - 1; ++c) {
            int high, low;
            if (c[0] == '%' && c[1] && c[2] && sscanf(c + 1, "%1x%1x", (unsigned *)&high, (unsigned *)&low) == 2) {
                path[n++] = (char)(high * 16 + low);
                c += 2;
            } else {
                path[n++] = *c;
            }
        }
        path[n] = 0;
    } else if (url[0] == '/') {
        copy_text(path, sizeof path, url);
    } else if (strncmp(url, "https://", 8) == 0 || strncmp(url, "http://", 7) == 0) {
        if (!cover_cached(url, path, sizeof path))
            path[0] = 0;
    }
    if (strcmp(path, m.art_path) == 0)
        return;
    copy_text(m.art_path, sizeof m.art_path, path);
    m.has_seed = false;
    FILE *file = path[0] ? fopen(path, "rb") : NULL;
    if (!file)
        return;
    DeskImage image;
    char error[128];
    bool loaded = desk_image_load(file, &image, 8u << 20, DESK_IMAGE_SHRINK, error, sizeof error);
    fclose(file);
    if (!loaded)
        return;
    static size_t counts[4096];
    memset(counts, 0, sizeof counts);
    size_t pixels = (size_t)image.width * image.height;
    size_t step = pixels > 65536 ? pixels / 65536 : 1;
    for (size_t i = 0; i < pixels; i += step) {
        const unsigned char *px = image.pixels + i * 4;
        if (px[3] < 128)
            continue;
        counts[(px[0] >> 4) << 8 | (px[1] >> 4) << 4 | px[2] >> 4]++;
    }
    free(image.pixels);
    uint32_t colors[4096];
    size_t population[4096], count = 0;
    for (int i = 0; i < 4096; ++i) {
        if (!counts[i])
            continue;
        uint32_t r = (uint32_t)(i >> 8) * 17, g = (uint32_t)(i >> 4 & 15) * 17, b = (uint32_t)(i & 15) * 17;
        colors[count] = r << 16 | g << 8 | b;
        population[count++] = counts[i];
    }
    if (count) {
        m.seed = desk_scheme_seed(colors, population, count);
        m.has_seed = true;
    }
}

static void media_changed(void)
{
    cover_update();
    services_changed(WATCH_MEDIA);
}

/* Reading properties */

static int read_variant_string(sd_bus_message *message, char *dest, size_t size)
{
    char type;
    const char *contents;
    int r = sd_bus_message_peek_type(message, &type, &contents);
    if (r < 0)
        return r;
    if (strcmp(contents, "s") == 0 || strcmp(contents, "o") == 0) {
        const char *text;
        if ((r = sd_bus_message_read(message, "v", contents, &text)) < 0)
            return r;
        copy_text(dest, size, text);
        return 1;
    }
    if (strcmp(contents, "as") == 0) { /* xesam:artist: the names, joined. */
        if ((r = sd_bus_message_enter_container(message, 'v', "as")) < 0)
            return r;
        if ((r = sd_bus_message_enter_container(message, 'a', "s")) < 0)
            return r;
        dest[0] = 0;
        const char *text;
        while ((r = sd_bus_message_read(message, "s", &text)) > 0) {
            size_t used = strlen(dest);
            snprintf(dest + used, size - used, "%s%s", used ? ", " : "", text);
        }
        sd_bus_message_exit_container(message);
        sd_bus_message_exit_container(message);
        return 1;
    }
    return sd_bus_message_skip(message, "v");
}

static int read_variant_int(sd_bus_message *message, int64_t *out)
{
    char type;
    const char *contents;
    int r = sd_bus_message_peek_type(message, &type, &contents);
    if (r < 0)
        return r;
    if (strcmp(contents, "x") == 0) {
        return sd_bus_message_read(message, "v", "x", out);
    } else if (strcmp(contents, "t") == 0) {
        uint64_t value;
        r = sd_bus_message_read(message, "v", "t", &value);
        *out = (int64_t)value;
        return r;
    } else if (strcmp(contents, "i") == 0) {
        int32_t value;
        r = sd_bus_message_read(message, "v", "i", &value);
        *out = value;
        return r;
    } else if (strcmp(contents, "u") == 0) {
        uint32_t value;
        r = sd_bus_message_read(message, "v", "u", &value);
        *out = value;
        return r;
    } else if (strcmp(contents, "d") == 0) {
        double value;
        r = sd_bus_message_read(message, "v", "d", &value);
        *out = (int64_t)value;
        return r;
    }
    return sd_bus_message_skip(message, "v");
}

static int read_variant_bool(sd_bus_message *message, bool *out)
{
    char type;
    const char *contents;
    int r = sd_bus_message_peek_type(message, &type, &contents);
    if (r < 0)
        return r;
    if (strcmp(contents, "b") != 0)
        return sd_bus_message_skip(message, "v");
    int value;
    r = sd_bus_message_read(message, "v", "b", &value);
    *out = value;
    return r;
}

static int read_metadata(sd_bus_message *message, struct player *p)
{
    int r = sd_bus_message_enter_container(message, 'v', "a{sv}");
    if (r < 0)
        return sd_bus_message_skip(message, "v");
    char track[256];
    copy_text(track, sizeof track, p->track);
    p->title[0] = p->artist[0] = p->album[0] = p->art_url[0] = p->track[0] = 0;
    p->length = 0;
    if ((r = sd_bus_message_enter_container(message, 'a', "{sv}")) < 0)
        return r;
    while ((r = sd_bus_message_enter_container(message, 'e', "sv")) > 0) {
        const char *key;
        if ((r = sd_bus_message_read(message, "s", &key)) < 0)
            return r;
        if (strcmp(key, "xesam:title") == 0)
            r = read_variant_string(message, p->title, sizeof p->title);
        else if (strcmp(key, "xesam:artist") == 0)
            r = read_variant_string(message, p->artist, sizeof p->artist);
        else if (strcmp(key, "xesam:album") == 0)
            r = read_variant_string(message, p->album, sizeof p->album);
        else if (strcmp(key, "mpris:artUrl") == 0)
            r = read_variant_string(message, p->art_url, sizeof p->art_url);
        else if (strcmp(key, "mpris:trackid") == 0)
            r = read_variant_string(message, p->track, sizeof p->track);
        else if (strcmp(key, "mpris:length") == 0)
            r = read_variant_int(message, &p->length);
        else
            r = sd_bus_message_skip(message, "v");
        if (r < 0)
            return r;
        sd_bus_message_exit_container(message);
    }
    sd_bus_message_exit_container(message);
    sd_bus_message_exit_container(message);
    if (strcmp(track, p->track) != 0) { /* A new track starts at 0. */
        p->position = 0;
        p->position_at = now_seconds();
    }
    return 1;
}

static void request_position(struct player *p);

/* An a{sv} of the Player interface's properties. */
static int read_player_properties(sd_bus_message *message, struct player *p)
{
    int r = sd_bus_message_enter_container(message, 'a', "{sv}");
    if (r < 0)
        return r;
    enum media_status was = p->status;
    bool track_changed = false;
    while ((r = sd_bus_message_enter_container(message, 'e', "sv")) > 0) {
        const char *key;
        if ((r = sd_bus_message_read(message, "s", &key)) < 0)
            return r;
        if (strcmp(key, "PlaybackStatus") == 0) {
            char status[16];
            r = read_variant_string(message, status, sizeof status);
            p->status = strcmp(status, "Playing") == 0  ? STATUS_PLAYING
                        : strcmp(status, "Paused") == 0 ? STATUS_PAUSED
                                                        : STATUS_STOPPED;
        } else if (strcmp(key, "Metadata") == 0) {
            r = read_metadata(message, p);
            track_changed = true;
        } else if (strcmp(key, "Position") == 0) {
            r = read_variant_int(message, &p->position);
            p->position_at = now_seconds();
        } else if (strcmp(key, "Rate") == 0) {
            double rate = 1;
            char type;
            const char *contents;
            sd_bus_message_peek_type(message, &type, &contents);
            if (contents && strcmp(contents, "d") == 0)
                r = sd_bus_message_read(message, "v", "d", &rate);
            else
                r = sd_bus_message_skip(message, "v");
            p->rate = rate > 0 ? rate : 1;
        } else if (strcmp(key, "CanGoNext") == 0) {
            r = read_variant_bool(message, &p->can_next);
        } else if (strcmp(key, "CanGoPrevious") == 0) {
            r = read_variant_bool(message, &p->can_previous);
        } else if (strcmp(key, "CanPlay") == 0) {
            r = read_variant_bool(message, &p->can_play);
        } else if (strcmp(key, "CanPause") == 0) {
            r = read_variant_bool(message, &p->can_pause);
        } else if (strcmp(key, "CanSeek") == 0) {
            r = read_variant_bool(message, &p->can_seek);
        } else if (strcmp(key, "CanControl") == 0) {
            r = read_variant_bool(message, &p->can_control);
        } else {
            r = sd_bus_message_skip(message, "v");
        }
        if (r < 0)
            return r;
        sd_bus_message_exit_container(message);
    }
    sd_bus_message_exit_container(message);
    double now = now_seconds();
    if (was != STATUS_PLAYING && p->status == STATUS_PLAYING)
        p->last_playing = now;
    if (was == STATUS_PLAYING && p->status != STATUS_PLAYING) {
        /* Hold the position where it stopped. */
        p->position += (int64_t)((now - p->position_at) * p->rate * 1e6);
        p->position_at = now;
    }
    if (p->status == STATUS_PLAYING)
        p->last_playing = now;
    if (was != p->status || track_changed)
        request_position(p);
    return 1;
}

/* Asking */

/* A reply's player: by name, as it was when asked. */
static struct player *reply_player(void *data)
{
    char *name = data;
    struct player *p = by_name(name);
    free(name);
    return p;
}

static int position_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct player *p = reply_player(data);
    if (!p || sd_bus_message_is_method_error(message, NULL))
        return 0;
    int64_t position;
    if (read_variant_int(message, &position) >= 0) {
        p->position = position;
        p->position_at = now_seconds();
        media_changed();
    }
    return 0;
}

static void ask(struct player *p, const char *interface, const char *member, sd_bus_message_handler_t reply,
                const char *types, ...)
{
    char *name = strdup(p->name);
    if (!name)
        return;
    sd_bus_message *call = NULL;
    if (sd_bus_message_new_method_call(m.bus, &call, p->name, MPRIS_PATH, interface, member) < 0) {
        free(name);
        return;
    }
    if (types) {
        va_list args;
        va_start(args, types);
        sd_bus_message_appendv(call, types, args);
        va_end(args);
    }
    if (sd_bus_call_async(m.bus, NULL, call, reply, name, 2000000) < 0)
        free(name);
    sd_bus_message_unref(call);
}

static void request_position(struct player *p)
{
    ask(p, "org.freedesktop.DBus.Properties", "Get", position_reply, "ss", MPRIS_PLAYER, "Position");
}

static int player_props_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct player *p = reply_player(data);
    if (!p || sd_bus_message_is_method_error(message, NULL))
        return 0;
    p->rate = 1;
    read_player_properties(message, p);
    media_changed();
    return 0;
}

static int identity_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct player *p = reply_player(data);
    if (!p)
        return 0;
    if (sd_bus_message_is_method_error(message, NULL) || read_variant_string(message, p->identity, sizeof p->identity) < 0 ||
        !p->identity[0])
        copy_text(p->identity, sizeof p->identity, p->name + strlen(MPRIS_PREFIX));
    media_changed();
    return 0;
}

static int owner_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct player *p = reply_player(data);
    const char *owner;
    if (!p || sd_bus_message_is_method_error(message, NULL) || sd_bus_message_read(message, "s", &owner) < 0)
        return 0;
    copy_text(p->owner, sizeof p->owner, owner);
    return 0;
}

static void player_add(const char *name, const char *owner)
{
    if (strncmp(name, MPRIS_PREFIX, strlen(MPRIS_PREFIX)) != 0 || by_name(name))
        return;
    struct player *p = NULL;
    for (int i = 0; i < MAX_PLAYERS && !p; ++i) {
        if (!m.players[i].used)
            p = &m.players[i];
    }
    if (!p)
        return;
    memset(p, 0, sizeof *p);
    p->used = true;
    p->rate = 1;
    copy_text(p->name, sizeof p->name, name);
    if (owner) {
        copy_text(p->owner, sizeof p->owner, owner);
    } else {
        char *copy = strdup(name);
        if (copy && sd_bus_call_method_async(m.bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                             "org.freedesktop.DBus", "GetNameOwner", owner_reply, copy, "s", name) < 0)
            free(copy);
    }
    ask(p, "org.freedesktop.DBus.Properties", "Get", identity_reply, "ss", MPRIS_ROOT, "Identity");
    ask(p, "org.freedesktop.DBus.Properties", "GetAll", player_props_reply, "s", MPRIS_PLAYER);
}

/* Signals */

static int owner_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name, *from, *to;
    if (sd_bus_message_read(message, "sss", &name, &from, &to) < 0)
        return 0;
    if (strncmp(name, MPRIS_PREFIX, strlen(MPRIS_PREFIX)) != 0)
        return 0;
    struct player *p = by_name(name);
    if (p && !*to) {
        p->used = false; /* It quit. */
        media_changed();
    } else if (!p && *to) {
        player_add(name, to);
    }
    return 0;
}

static int properties_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    struct player *p = by_owner(sd_bus_message_get_sender(message));
    const char *interface;
    if (!p || sd_bus_message_read(message, "s", &interface) < 0 || strcmp(interface, MPRIS_PLAYER) != 0)
        return 0;
    if (read_player_properties(message, p) >= 0)
        media_changed();
    return 0;
}

static int seeked(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    struct player *p = by_owner(sd_bus_message_get_sender(message));
    int64_t position;
    if (!p || sd_bus_message_read(message, "x", &position) < 0)
        return 0;
    p->position = position;
    p->position_at = now_seconds();
    media_changed();
    return 0;
}

static int names_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (sd_bus_message_is_method_error(message, NULL) || sd_bus_message_enter_container(message, 'a', "s") < 0)
        return 0;
    const char *name;
    while (sd_bus_message_read(message, "s", &name) > 0)
        player_add(name, NULL);
    return 0;
}

/* The bus */

static void bus_close(void)
{
    m.bus = sd_bus_flush_close_unref(m.bus);
    for (int i = 0; i < MAX_PLAYERS; ++i)
        m.players[i].used = false;
    media_changed();
}

static bool bus_open(void)
{
    if (sd_bus_open_user(&m.bus) < 0)
        return false;
    if (sd_bus_add_match(m.bus, NULL,
                         "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',"
                         "arg0namespace='org.mpris.MediaPlayer2'",
                         owner_changed, NULL) < 0 ||
        sd_bus_add_match(m.bus, NULL,
                         "type='signal',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',"
                         "path='" MPRIS_PATH "'",
                         properties_changed, NULL) < 0 ||
        sd_bus_add_match(m.bus, NULL,
                         "type='signal',interface='" MPRIS_PLAYER "',member='Seeked',path='" MPRIS_PATH "'", seeked,
                         NULL) < 0 ||
        sd_bus_call_method_async(m.bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                 "ListNames", names_reply, NULL, "") < 0)
        return false;
    return true;
}

void media_pollfd(struct pollfd *fd)
{
    int events = m.bus ? sd_bus_get_events(m.bus) : -1;
    int bus_fd = m.bus ? sd_bus_get_fd(m.bus) : -1;
    *fd = (struct pollfd){bus_fd >= 0 && events >= 0 ? bus_fd : -1, (short)(events > 0 ? events : 0), 0};
}

double media_deadline(void)
{
    if (!m.bus)
        return m.retry;
    double deadline = -1;
    uint64_t timeout;
    if (sd_bus_get_timeout(m.bus, &timeout) >= 0 && timeout != UINT64_MAX)
        deadline = (double)timeout / 1e6;
    /* A cover being fetched: looked for 4 times a second. */
    if (m.fetch_until > 0) {
        double look = now_seconds() + 0.25;
        if (deadline < 0 || look < deadline)
            deadline = look;
    }
    return deadline;
}

void media_dispatch(double now)
{
    if (m.fetch_until > 0 && (access(m.fetch_path, R_OK) == 0 || now >= m.fetch_until)) {
        m.fetch_until = 0;
        media_changed();
    }
    if (!m.bus && now >= m.retry && !bus_open()) {
        bus_close();
        m.retry = now + RETRY_SECONDS;
    }
    for (int turn = 0; m.bus && turn < 64; ++turn) {
        int r = sd_bus_process(m.bus, NULL);
        if (r < 0) {
            bus_close();
            m.retry = now + RETRY_SECONDS;
        }
        if (r <= 0)
            break;
    }
}

void media_stop(void)
{
    m.bus = sd_bus_flush_close_unref(m.bus);
}

/* Lua */

static double position_now(const struct player *p)
{
    double seconds = (double)p->position / 1e6;
    if (p->status == STATUS_PLAYING)
        seconds += (now_seconds() - p->position_at) * p->rate;
    if (p->length > 0 && seconds > (double)p->length / 1e6)
        seconds = (double)p->length / 1e6;
    return seconds < 0 ? 0 : seconds;
}

static void push_text(lua_State *L, const char *text)
{
    if (text && *text)
        lua_pushstring(L, text);
    else
        lua_pushnil(L);
}

static int media_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_MEDIA);
    const struct player *p = active();
    static const char *const statuses[] = {"stopped", "paused", "playing"};
    if (strcmp(key, "present") == 0) {
        lua_pushboolean(L, p != NULL);
    } else if (!p) {
        if (strcmp(key, "status") == 0)
            lua_pushstring(L, "stopped");
        else if (strcmp(key, "playing") == 0)
            lua_pushboolean(L, 0);
        else
            lua_pushnil(L);
    } else if (strcmp(key, "player") == 0) {
        push_text(L, p->identity);
    } else if (strcmp(key, "status") == 0) {
        lua_pushstring(L, statuses[p->status]);
    } else if (strcmp(key, "playing") == 0) {
        lua_pushboolean(L, p->status == STATUS_PLAYING);
    } else if (strcmp(key, "title") == 0) {
        push_text(L, p->title);
    } else if (strcmp(key, "artist") == 0) {
        push_text(L, p->artist);
    } else if (strcmp(key, "album") == 0) {
        push_text(L, p->album);
    } else if (strcmp(key, "art") == 0) {
        push_text(L, m.art_path);
    } else if (strcmp(key, "art_url") == 0) {
        push_text(L, p->art_url);
    } else if (strcmp(key, "length") == 0) {
        if (p->length > 0)
            lua_pushnumber(L, (double)p->length / 1e6);
        else
            lua_pushnil(L);
    } else if (strcmp(key, "position") == 0) {
        /* Moves while it plays: a binding that reads it builds every second. */
        if (p->status == STATUS_PLAYING)
            script_reads(L, WATCH_SECOND);
        lua_pushnumber(L, position_now(p));
    } else if (strcmp(key, "seed") == 0) {
        if (m.has_seed) {
            char text[8];
            snprintf(text, sizeof text, "#%06x", m.seed & 0xffffff);
            lua_pushstring(L, text);
        } else {
            lua_pushnil(L);
        }
    } else if (strcmp(key, "can_next") == 0) {
        lua_pushboolean(L, p->can_next);
    } else if (strcmp(key, "can_previous") == 0) {
        lua_pushboolean(L, p->can_previous);
    } else if (strcmp(key, "can_seek") == 0) {
        lua_pushboolean(L, p->can_seek && p->length > 0);
    } else {
        return luaL_error(L, "media has present, player, status, playing, title, artist, album, art, art_url, "
                             "length, position, seed, can_next, can_previous, can_seek and its functions, not %s",
                          key);
    }
    return 1;
}

static int ignore_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)message, (void)error;
    free(data);
    return 0;
}

static int player_call(lua_State *L, const char *member, const char *what)
{
    script_no_binding(L, what);
    struct player *p = active();
    if (!p || !m.bus) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "nothing is playing");
        return 2;
    }
    ask(p, MPRIS_PLAYER, member, ignore_reply, NULL);
    lua_pushboolean(L, 1);
    return 1;
}

static int media_play_pause(lua_State *L) { return player_call(L, "PlayPause", "media.play_pause()"); }
static int media_next(lua_State *L) { return player_call(L, "Next", "media.next()"); }
static int media_previous(lua_State *L) { return player_call(L, "Previous", "media.previous()"); }

/* media.seek(seconds): to that place in the track. */
static int media_seek(lua_State *L)
{
    double seconds = luaL_checknumber(L, 1);
    script_no_binding(L, "media.seek()");
    struct player *p = active();
    if (!p || !m.bus || !p->can_seek || !p->track[0]) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "it can't seek");
        return 2;
    }
    int64_t to = (int64_t)(seconds * 1e6);
    if (to < 0)
        to = 0;
    if (p->length > 0 && to > p->length)
        to = p->length;
    ask(p, MPRIS_PLAYER, "SetPosition", ignore_reply, "ox", p->track, to);
    p->position = to; /* Shown at once; Seeked confirms it. */
    p->position_at = now_seconds();
    services_changed(WATCH_MEDIA);
    lua_pushboolean(L, 1);
    return 1;
}

void media_lua(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"play_pause", media_play_pause}, {"next", media_next}, {"previous", media_previous},
        {"seek", media_seek},             {NULL, NULL},
    };
    lua_newtable(L);
    luaL_setfuncs(L, functions, 0);
    lua_newtable(L);
    lua_pushcfunction(L, media_index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "media");
}
