/* The wallpaper's state, served the way wall's renderer serves it, so `wall
   --set`, `wall --get` and `--reload` work against callia unchanged: the
   control socket $XDG_RUNTIME_DIR/wall-<hash>.sock with its lock beside it,
   the selection in ~/.local/state/wall/selection, the palette written by
   `wall --generate-colors` to ~/.cache/wall/colors.conf. wallpaper.lua draws
   it. While wall's renderer holds the lock, callia waits and takes over when
   it quits. */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <lua.h>
#include <lauxlib.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define PACKET_MAX (4095 + 128) /* wall's WALL_PACKET_MAX. */
#define RETRY_SECONDS 2.0       /* How often to try for the lock while wall's renderer has it. */

static const char *const mode_names[] = {"fill", "fit", "stretch", "center", "solid"};

static struct {
    char *path;          /* Absolute; NULL for none. */
    char mode[8];
    char background[8];  /* "#rrggbb". */
    bool colors;         /* wall.conf's [colors] enabled. */
    bool owned;          /* callia holds the lock and the socket. */
    bool stopped;        /* `wall --stop` came: don't take it again. */
    bool said_waiting;
    int lock, listener;
    char *socket_path;
    double retry_at;
    /* The decoded wallpaper, and the one before it (for the fade), as images. */
    char *image, *previous, *map;
    char *soft, *previous_soft; /* Very blurred, for frosted glass. */
    char *decoding; /* The path the worker decodes. */
} w = {.lock = -1, .listener = -1};

/* Decode what's set on the worker, unless there's nothing to draw. */
static void decode(void)
{
    if (!w.path || strcmp(w.mode, "solid") == 0)
        return;
    if (w.decoding && strcmp(w.decoding, w.path) == 0)
        return;
    free(w.decoding);
    w.decoding = strdup(w.path);
    gallery_decode(w.path);
}

static void decoded(const char *path, const char *image, const char *map, const char *soft, const char *error)
{
    bool current = w.decoding && strcmp(path, w.decoding) == 0;
    if (!image) {
        fprintf(stderr, "callia: the wallpaper %s: %s\n", path, error ? error : "can't decode it");
        if (current) {
            free(w.decoding);
            w.decoding = NULL;
        }
        return;
    }
    if (!current) { /* Superseded while it decoded. */
        render_image_drop(image);
        if (map)
            render_image_drop(map);
        if (soft)
            render_image_drop(soft);
        return;
    }
    free(w.decoding);
    w.decoding = NULL;
    if (!callia_app)
        share_look(); /* The login screen's copy follows. */
    if (w.previous) {
        render_image_drop(w.previous);
        free(w.previous);
    }
    if (w.map) { /* Only the newest one's transition plays. */
        render_image_drop(w.map);
        free(w.map);
    }
    if (w.previous_soft) {
        render_image_drop(w.previous_soft);
        free(w.previous_soft);
    }
    w.previous_soft = w.soft;
    w.soft = soft ? strdup(soft) : NULL;
    w.previous = w.image;
    w.image = strdup(image);
    w.map = map ? strdup(map) : NULL;
    services_changed(WATCH_WALLPAPER);
}

static bool known_mode(const char *mode)
{
    for (size_t i = 0; i < sizeof mode_names / sizeof *mode_names; ++i)
        if (strcmp(mode, mode_names[i]) == 0)
            return true;
    return false;
}

/* Paths */

static char *xdg_path(const char *variable, const char *fallback, const char *rest)
{
    const char *base = getenv(variable), *home = getenv("HOME");
    char *path = NULL;
    if (base && base[0] == '/') {
        if (asprintf(&path, "%s/%s", base, rest) < 0)
            path = NULL;
    } else if (home && home[0]) {
        if (asprintf(&path, "%s/%s/%s", home, fallback, rest) < 0)
            path = NULL;
    }
    return path;
}

/* wall's executable: /usr/bin/wall on PATH is util-linux's broadcast tool. */
static char *wall_program(void)
{
    const char *override = getenv("DWL_WALL"), *home = getenv("HOME");
    if (override && override[0] == '/' && access(override, X_OK) == 0)
        return strdup(override);
    if (access("/usr/local/bin/wall", X_OK) == 0)
        return strdup("/usr/local/bin/wall");
    const char *suffixes[] = {"/.local/bin/wall", "/Projects/desktop/wall/wall"};
    for (size_t i = 0; home && home[0] && i < 2; ++i) {
        char *path;
        if (asprintf(&path, "%s%s", home, suffixes[i]) < 0)
            return NULL;
        if (access(path, X_OK) == 0)
            return path;
        free(path);
    }
    return NULL;
}

/* wall.conf */

static void config_entry(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)line;
    bool apply = *(bool *)data;
    if (!key)
        return;
    if (strcmp(section, "wallpaper") == 0 && strcmp(key, "background") == 0) {
        if (value[0] == '#' && strlen(value) == 7 && strspn(value + 1, "0123456789abcdefABCDEF") == 6)
            snprintf(w.background, sizeof w.background, "%s", value);
    } else if (strcmp(section, "colors") == 0 && strcmp(key, "enabled") == 0) {
        desk_parse_bool(value, &w.colors);
    } else if (apply && strcmp(section, "wallpaper") == 0 && strcmp(key, "mode") == 0) {
        if (known_mode(value))
            snprintf(w.mode, sizeof w.mode, "%s", value);
    } else if (apply && strcmp(section, "wallpaper") == 0 && strcmp(key, "path") == 0) {
        free(w.path);
        w.path = value[0] ? desk_expand_home(value) : NULL;
    }
}

/* The background and [colors]; with apply, the path and mode too. */
static void config_load(bool apply)
{
    snprintf(w.background, sizeof w.background, "#353535");
    w.colors = false;
    char *path = desk_config_path("wall");
    if (path)
        desk_ini_load(path, config_entry, &apply);
    free(path);
}

/* The saved selection: one WALL1 SET packet, as wall writes it. */
static bool selection_load(void)
{
    char *path = xdg_path("XDG_STATE_HOME", ".local/state", "wall/selection");
    FILE *file = path ? fopen(path, "rb") : NULL;
    free(path);
    if (!file)
        return false;
    char packet[PACKET_MAX + 1];
    size_t length = fread(packet, 1, PACKET_MAX, file);
    fclose(file);
    const char *fields[4];
    size_t at = 0;
    for (int i = 0; i < 4; ++i) {
        char *end = memchr(packet + at, 0, length - at);
        if (at >= length || !end)
            return false;
        fields[i] = packet + at;
        at = (size_t)(end - packet) + 1;
    }
    if (strcmp(fields[0], "WALL1") || strcmp(fields[1], "SET") || !known_mode(fields[2]) || fields[3][0] != '/')
        return false;
    snprintf(w.mode, sizeof w.mode, "%s", fields[2]);
    free(w.path);
    w.path = strdup(fields[3]);
    return true;
}

static void selection_save(void)
{
    char *path = xdg_path("XDG_STATE_HOME", ".local/state", "wall/selection");
    if (!path || !w.path) {
        free(path);
        return;
    }
    char *slash = strrchr(path, '/');
    *slash = '\0';
    int error = desk_mkdirs(path, 0700);
    *slash = '/';
    DeskAtomic atomic;
    if (!error)
        error = desk_atomic_open(&atomic, path, 0600);
    if (!error) {
        fprintf(atomic.file, "WALL1%cSET%c%s%c%s%c", 0, 0, w.mode, 0, w.path, 0);
        error = desk_atomic_commit(&atomic, true);
        desk_atomic_abort(&atomic);
    }
    if (error)
        fprintf(stderr, "callia: can't save %s: %s\n", path, strerror(error));
    free(path);
}

/* The palette, from wall, in a detached process: it takes a moment. */
static void colors_publish(void)
{
    if (!w.colors || !w.path || strcmp(w.mode, "solid") == 0)
        return;
    char *program = wall_program();
    char *target = xdg_path("XDG_CACHE_HOME", ".cache", "wall/colors.conf");
    if (!program || !target) {
        if (!program)
            fprintf(stderr, "callia: can't find wall for the palette (set DWL_WALL)\n");
        free(program);
        free(target);
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() != 0)
            _exit(0);
        execl("/bin/sh", "sh", "-c",
              "mkdir -p \"${2%/*}\" && \"$0\" --generate-colors \"$1\" > \"$2.callia\" && mv -f \"$2.callia\" \"$2\""
              " || rm -f \"$2.callia\"",
              program, w.path, target, (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
    free(program);
    free(target);
}

/* An image callia can show: a PNG, JPEG, WebP or SVG it can open. */
static bool image_ok(const char *path, char *error, size_t size)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        snprintf(error, size, "cannot open %s: %s", path, strerror(errno));
        return false;
    }
    unsigned char head[12] = {0};
    size_t got = fread(head, 1, sizeof head, file);
    fclose(file);
    bool png = got >= 8 && memcmp(head, "\x89PNG\r\n\x1a\n", 8) == 0;
    bool jpeg = got >= 3 && head[0] == 0xff && head[1] == 0xd8 && head[2] == 0xff;
    bool webp = got >= 12 && memcmp(head, "RIFF", 4) == 0 && memcmp(head + 8, "WEBP", 4) == 0;
    const char *dot = strrchr(path, '.');
    bool svg = dot && strcasecmp(dot, ".svg") == 0;
    if (!png && !jpeg && !webp && !svg && !video_is(path)) {
        snprintf(error, size, "%s is not a PNG, JPEG, WebP or SVG image, or a video", path);
        return false;
    }
    return true;
}

/* Change it. NULL mode keeps the current one. */
static bool set(const char *path, const char *mode, char *error, size_t size)
{
    if (mode && mode[0] && !known_mode(mode)) {
        snprintf(error, size, "unknown mode %s", mode);
        return false;
    }
    char *absolute = realpath(path, NULL);
    if (!absolute) {
        snprintf(error, size, "cannot open %s: %s", path, strerror(errno));
        return false;
    }
    if (!image_ok(absolute, error, size)) {
        free(absolute);
        return false;
    }
    free(w.path);
    w.path = absolute;
    if (mode && mode[0])
        snprintf(w.mode, sizeof w.mode, "%s", mode);
    selection_save();
    colors_publish();
    decode();
    if (strcmp(w.mode, "solid") == 0)
        share_look(); /* No picture to decode: the login screen's copy goes now. */
    services_changed(WATCH_WALLPAPER);
    return true;
}

const char *wallpaper_current(const char **mode)
{
    *mode = w.mode;
    return w.path;
}

/* The socket */

static uint64_t hash_path(const char *path)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const unsigned char *byte = (const unsigned char *)path; *byte; ++byte)
        hash = (hash ^ *byte) * UINT64_C(1099511628211);
    return hash;
}

/* wall's name for this session's socket, from the Wayland socket's real path. */
static char *socket_path(void)
{
    const char *runtime = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
    if (!runtime || runtime[0] != '/')
        return NULL;
    if (!display || !display[0])
        display = "wayland-0";
    char *joined = NULL;
    if (display[0] != '/' && asprintf(&joined, "%s/%s", runtime, display) < 0)
        return NULL;
    char *resolved = realpath(joined ? joined : display, NULL);
    free(joined);
    if (!resolved)
        return NULL;
    char *path;
    if (asprintf(&path, "%s/wall-%016llx.sock", runtime, (unsigned long long)hash_path(resolved)) < 0)
        path = NULL;
    free(resolved);
    return path;
}

static void release(void)
{
    if (w.listener >= 0) {
        close(w.listener);
        if (w.socket_path)
            unlink(w.socket_path);
    }
    if (w.lock >= 0)
        close(w.lock);
    w.listener = w.lock = -1;
    if (w.owned) {
        w.owned = false;
        services_changed(WATCH_WALLPAPER);
    }
}

/* Take the lock and the socket, as wall's renderer does. */
static void take(void)
{
    if (w.owned || w.stopped)
        return;
    if (!w.socket_path && !(w.socket_path = socket_path()))
        return;
    char *lock_path;
    if (asprintf(&lock_path, "%s.lock", w.socket_path) < 0)
        return;
    w.lock = open(lock_path, O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    free(lock_path);
    if (w.lock < 0 || flock(w.lock, LOCK_EX | LOCK_NB) != 0) {
        if (w.lock >= 0 && errno == EWOULDBLOCK && !w.said_waiting) {
            fprintf(stderr, "callia: wall's renderer draws the wallpaper; callia takes over when it quits "
                            "(wall --stop)\n");
            w.said_waiting = true;
        }
        if (w.lock >= 0)
            close(w.lock);
        w.lock = -1;
        return;
    }
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    if (strlen(w.socket_path) >= sizeof address.sun_path) {
        release();
        return;
    }
    strcpy(address.sun_path, w.socket_path);
    unlink(w.socket_path); /* Ours now that we hold the lock: what's there is stale. */
    w.listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    mode_t previous = umask(0177);
    int bound = w.listener >= 0 ? bind(w.listener, (struct sockaddr *)&address, sizeof address) : -1;
    umask(previous);
    if (bound < 0 || listen(w.listener, 16) < 0) {
        fprintf(stderr, "callia: can't serve %s: %s\n", w.socket_path, strerror(errno));
        release();
        return;
    }
    if (w.said_waiting)
        fprintf(stderr, "callia: draws the wallpaper now\n");
    w.said_waiting = false;
    w.owned = true;
    /* wall may have changed it before it quit. */
    selection_load();
    config_load(false);
    decode();
    services_changed(WATCH_WALLPAPER);
}

static void reply(int fd, const char *error)
{
    char packet[PACKET_MAX];
    int length;
    if (error)
        length = snprintf(packet, sizeof packet, "ERR%c%s%c", 0, error, 0);
    else
        length = snprintf(packet, sizeof packet, "OK%c", 0);
    if (length > 0)
        send(fd, packet, (size_t)length < sizeof packet ? (size_t)length : sizeof packet, MSG_NOSIGNAL);
}

static void reply_get(int fd)
{
    char packet[PACKET_MAX];
    int length = snprintf(packet, sizeof packet, "OK%c%s%c%s%c", 0, w.mode, 0, w.path ? w.path : "", 0);
    if (length > 0 && (size_t)length < sizeof packet)
        send(fd, packet, (size_t)length, MSG_NOSIGNAL);
    else
        reply(fd, "path too long");
}

/* One request per connection, as wall's CLI sends them. */
static void serve(int fd)
{
    struct ucred peer;
    socklen_t size = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0 || peer.uid != geteuid())
        return;
    struct pollfd wait = {fd, POLLIN, 0};
    if (poll(&wait, 1, 250) <= 0)
        return;
    char packet[PACKET_MAX + 1];
    ssize_t length = recv(fd, packet, PACKET_MAX + 1, MSG_TRUNC);
    if (length <= 0 || length > PACKET_MAX || packet[length - 1] != 0) {
        reply(fd, "invalid WALL1 request or packet length");
        return;
    }
    const char *fields[4] = {0};
    int count = 0;
    for (ssize_t at = 0; at < length && count < 4; ++count) {
        fields[count] = packet + at;
        at += (ssize_t)strlen(packet + at) + 1;
    }
    if (count < 2 || strcmp(fields[0], "WALL1") != 0) {
        reply(fd, "invalid WALL1 request or packet length");
    } else if (strcmp(fields[1], "GET") == 0) {
        reply_get(fd);
    } else if (strcmp(fields[1], "RELOAD") == 0) {
        config_load(false);
        services_changed(WATCH_WALLPAPER);
        colors_publish();
        reply(fd, NULL);
    } else if (strcmp(fields[1], "STOP") == 0) {
        w.stopped = true;
        release();
        reply(fd, NULL);
    } else if (strcmp(fields[1], "SET") == 0 && count == 4 && fields[3][0] == '/') {
        char error[512];
        reply(fd, set(fields[3], fields[2], error, sizeof error) ? NULL : error);
    } else {
        reply(fd, "invalid WALL1 request or packet length");
    }
}

/* The service */

void wallpaper_start(void)
{
    snprintf(w.mode, sizeof w.mode, "fill");
    gallery_start(decoded);
    config_load(true);
    selection_load();
    take();
    w.retry_at = now_seconds() + RETRY_SECONDS;
}

/* An app's: the wallpaper as wall last set it, decoded with its subject's
   map, for a preview (Settings' transition), and the picker's folders. It
   never takes the wallpaper, and cuts no subjects out: the shell does. */
void wallpaper_watch(void)
{
    snprintf(w.mode, sizeof w.mode, "fill");
    gallery_start(decoded);
    config_load(true);
    selection_load();
    decode();
}

void wallpaper_stop(void)
{
    release();
    gallery_stop();
    free(w.path);
    free(w.socket_path);
    free(w.image);
    free(w.previous);
    free(w.map);
    free(w.soft);
    free(w.previous_soft);
    w.map = w.soft = w.previous_soft = NULL;
    free(w.decoding);
    w.path = w.socket_path = w.image = w.previous = w.decoding = NULL;
}

void wallpaper_pollfd(struct pollfd *fd)
{
    *fd = (struct pollfd){w.listener, POLLIN, 0};
}

/* When to try taking the wallpaper again, or -1 for never. */
double wallpaper_deadline(void)
{
    if (callia_app) /* The shell's: an app never takes the wallpaper. */
        return -1;
    return w.owned || w.stopped ? -1 : w.retry_at;
}

void wallpaper_dispatch(bool readable, double now)
{
    if (callia_app || callia_greeter)
        return;
    if (!w.owned && !w.stopped && now >= w.retry_at) {
        take();
        w.retry_at = now + RETRY_SECONDS;
    }
    if (!readable || w.listener < 0)
        return;
    for (int i = 0; i < 16; ++i) {
        int client = accept4(w.listener, NULL, NULL, SOCK_CLOEXEC);
        if (client < 0)
            break;
        serve(client);
        close(client);
    }
}

/* Lua */

static int wallpaper_set(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    const char *mode = luaL_optstring(L, 2, NULL);
    char error[512];
    char *expanded = desk_expand_home(path);
    bool ok = expanded && set(expanded, mode, error, sizeof error);
    free(expanded);
    lua_pushboolean(L, ok);
    if (ok)
        return 1;
    lua_pushstring(L, error);
    return 2;
}

static int wallpaper_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_WALLPAPER);
    if (strcmp(key, "path") == 0) {
        if (w.path && strcmp(w.mode, "solid") != 0)
            lua_pushstring(L, w.path);
        else
            lua_pushnil(L);
    } else if (strcmp(key, "mode") == 0) {
        lua_pushstring(L, w.mode);
    } else if (strcmp(key, "background") == 0) {
        lua_pushstring(L, w.background);
    } else if (strcmp(key, "owned") == 0) {
        lua_pushboolean(L, w.owned);
    } else if (strcmp(key, "soft") == 0) {
        if (w.soft && strcmp(w.mode, "solid") != 0)
            lua_pushstring(L, w.soft);
        else
            lua_pushnil(L);
    } else if (strcmp(key, "map") == 0) {
        if (w.map && w.image && strcmp(w.mode, "solid") != 0)
            lua_pushstring(L, w.map);
        else
            lua_pushnil(L);
    } else if (strcmp(key, "video") == 0) {
        /* Set to a video: it, played over the image (its poster frame). */
        if (w.path && w.image && strcmp(w.mode, "solid") != 0 && video_is(w.path))
            lua_pushstring(L, w.path);
        else
            lua_pushnil(L);
    } else if (strcmp(key, "image") == 0) {
        if (w.image && strcmp(w.mode, "solid") != 0)
            lua_pushstring(L, w.image);
        else
            lua_pushnil(L);
    } else {
        return luaL_error(L, "wallpaper has path, image, video, soft, map, mode, background and owned, not %s", key);
    }
    return 1;
}

void wallpaper_lua(lua_State *L)
{
    static const luaL_Reg functions[] = {{"set", wallpaper_set}, {NULL, NULL}};
    lua_newtable(L);
    luaL_setfuncs(L, functions, 0);
    gallery_lua(L);
    lua_newtable(L);
    lua_pushcfunction(L, wallpaper_index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "wallpaper");
}
