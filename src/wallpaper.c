/* The wallpaper: which one it is, followed and set. picker.conf's
   [wallpaper] backend says who draws it:

     callia  callia-picker itself: apps/wallpaper.lua, under the windows. The
             choice is kept in ~/.local/state/callia-picker/wallpaper. Plasma
             is given the same picture, for when callia isn't running.
     skwd    skwd: set with `skwd-helm apply`, and followed in its state,
             ~/.cache/skwd-wall-v2/last-wallpaper.json.

   The picture is decoded on gallery.c's worker, once something reads it. */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <errno.h>
#include <limits.h>
#include <lua.h>
#include <lauxlib.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct {
    bool started, skwd; /* skwd: the backend. */
    char *path; /* Absolute; NULL for none. */
    char *state;
    DeskWatch watch;
    bool wanted; /* Something read the picture itself: decode it, and each after. */
    /* The decoded wallpaper, its subject's map and it very blurred (for
       frosted glass), as images; and the ones before, for a transition. */
    char *image, *previous, *map, *soft, *previous_soft;
    char *decoding; /* The path the worker decodes. */
} w = {.watch = {.fd = -1}};

static void drop(char **image)
{
    if (*image)
        render_image_drop(*image);
    free(*image);
    *image = NULL;
}

static void decode(void)
{
    if (!w.wanted || !w.path || (w.decoding && strcmp(w.decoding, w.path) == 0))
        return;
    free(w.decoding);
    w.decoding = strdup(w.path);
    gallery_decode(w.path);
}

static void decoded(const char *path, const char *image, const char *map, const char *soft, const char *error)
{
    bool current = w.decoding && strcmp(path, w.decoding) == 0;
    if (!image) {
        fprintf(stderr, "callia-picker: the wallpaper %s: %s\n", path, error ? error : "can't decode it");
    } else if (!current) { /* Superseded while it decoded. */
        render_image_drop(image);
        if (map)
            render_image_drop(map);
        if (soft)
            render_image_drop(soft);
    }
    if (!current)
        return;
    free(w.decoding);
    w.decoding = NULL;
    if (!image)
        return;
    drop(&w.previous);
    drop(&w.previous_soft);
    drop(&w.map);
    w.previous = w.image;
    w.previous_soft = w.soft;
    w.image = strdup(image);
    w.soft = soft ? strdup(soft) : NULL;
    w.map = map ? strdup(map) : NULL;
    services_changed(WATCH_WALLPAPER);
}

/* Backends */

static char *in_home(const char *variable, const char *fallback, const char *rest)
{
    const char *base = getenv(variable), *home = getenv("HOME");
    char *path = NULL;
    int length = base && base[0] == '/' ? asprintf(&path, "%s/%s", base, rest)
                 : home && home[0]      ? asprintf(&path, "%s/%s/%s", home, fallback, rest)
                                        : -1;
    return length < 0 ? NULL : path;
}

static char *skwd_state(void)
{
    return in_home("XDG_CACHE_HOME", ".cache", "skwd-wall-v2/last-wallpaper.json");
}

static char *own_state(void)
{
    return in_home("XDG_STATE_HOME", ".local/state", "callia-picker/wallpaper");
}

static bool read_file(const char *path, char *text, size_t size)
{
    FILE *file = path ? fopen(path, "r") : NULL;
    if (!file)
        return false;
    text[fread(text, 1, size - 1, file)] = 0;
    fclose(file);
    return true;
}

/* "path" of the one flat JSON object in skwd's state, or NULL. */
static char *read_skwd(const char *state)
{
    char text[16384];
    char *at = read_file(state, text, sizeof text) ? strstr(text, "\"path\"") : NULL;
    if (!at)
        return NULL;
    at += strlen("\"path\"");
    at += strspn(at, " \t\r\n:");
    if (*at++ != '"')
        return NULL;
    char *out = at, *start = at;
    for (; *at && *at != '"'; ++at) {
        if (*at == '\\' && (at[1] == '"' || at[1] == '\\' || at[1] == '/'))
            ++at;
        *out++ = *at;
    }
    if (*at != '"')
        return NULL;
    *out = 0;
    return start[0] == '/' ? strdup(start) : NULL;
}

static char *read_state(void)
{
    if (w.skwd)
        return read_skwd(w.state);
    char text[PATH_MAX];
    if (read_file(w.state, text, sizeof text))
        return text[0] == '/' ? strdup(text) : NULL;
    /* Never set here: what skwd had, when it was there. */
    char *state = skwd_state(), *path = read_skwd(state);
    free(state);
    return path;
}

static int save(const char *path)
{
    if (!w.state)
        return ENOENT;
    char *slash = strrchr(w.state, '/');
    *slash = 0;
    int error = desk_mkdirs(w.state, 0700);
    *slash = '/';
    DeskAtomic atomic;
    if (error || (error = desk_atomic_open(&atomic, w.state, 0600)) != 0)
        return error;
    fputs(path, atomic.file); /* No newline: a name may end in one. */
    error = desk_atomic_commit(&atomic, true);
    desk_atomic_abort(&atomic);
    return error;
}

static int apply(const char *path)
{
    if (w.skwd) {
        char *argv[] = {"skwd-helm", "apply", (char *)path, NULL};
        return desk_spawn(argv, NULL, NULL);
    }
    int error = save(path);
    if (error)
        return error;
    /* What draws it, unless it's running: a second one ends at once. */
    app_spawn("wallpaper");
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    if (desktop && strstr(desktop, "KDE") && !video_is(path)) {
        char *argv[] = {"plasma-apply-wallpaperimage", (char *)path, NULL};
        desk_spawn(argv, NULL, NULL); /* Not there: nothing lost. */
    }
    return 0;
}

static void config_entry(void *data, const char *section, const char *key, const char *value, int line)
{
    if (!key || strcmp(section, "wallpaper") != 0 || strcmp(key, "backend") != 0)
        return;
    if (strcmp(value, "skwd") == 0 || strcmp(value, "callia") == 0)
        *(bool *)data = strcmp(value, "skwd") == 0;
    else
        fprintf(stderr, "callia-picker: picker.conf:%d: backend is callia or skwd\n", line);
}

static bool config_skwd(void)
{
    bool skwd = false;
    char *conf = NULL;
    if (callia_config_directory && asprintf(&conf, "%s/picker.conf", callia_config_directory) >= 0) {
        desk_ini_load(conf, config_entry, &skwd);
        free(conf);
    }
    return skwd;
}

static void follow(void)
{
    char *path = read_state();
    if (!path || (w.path && strcmp(path, w.path) == 0)) {
        free(path);
        return;
    }
    free(w.path);
    w.path = path;
    decode();
    services_changed(WATCH_WALLPAPER);
}

/* The service */

static void backend_open(bool skwd)
{
    desk_watch_close(&w.watch);
    free(w.state);
    w.skwd = skwd;
    w.state = skwd ? skwd_state() : own_state();
    if (w.state)
        desk_watch_open(&w.watch, w.state);
    follow();
}

void wallpaper_start(void)
{
    gallery_start(decoded);
    w.started = true;
    backend_open(config_skwd());
}

/* picker.conf changed. */
void wallpaper_reload(void)
{
    if (!w.started)
        return;
    bool skwd = config_skwd();
    if (skwd != w.skwd)
        backend_open(skwd);
}

void wallpaper_stop(void)
{
    desk_watch_close(&w.watch);
    gallery_stop();
    drop(&w.image);
    drop(&w.previous);
    drop(&w.map);
    drop(&w.soft);
    drop(&w.previous_soft);
    free(w.path);
    free(w.state);
    free(w.decoding);
    w.path = w.state = w.decoding = NULL;
}

void wallpaper_pollfd(struct pollfd *fd)
{
    *fd = (struct pollfd){w.watch.fd, POLLIN, 0};
}

void wallpaper_dispatch(short revents)
{
    if (revents && desk_watch_changed(&w.watch, revents))
        follow();
}

/* Lua */

/* wallpaper.set(path): true, or false and why. */
static int wallpaper_set(lua_State *L)
{
    char *expanded = desk_expand_home(luaL_checkstring(L, 1));
    char *path = expanded ? realpath(expanded, NULL) : NULL;
    int error = path ? apply(path) : errno;
    free(expanded);
    if (error) {
        free(path);
        lua_pushboolean(L, false);
        lua_pushstring(L, error == ENOENT ? w.skwd ? "no such file, or skwd-helm isn't installed" : "no such file" : strerror(error));
        return 2;
    }
    free(w.path);
    w.path = path;
    decode();
    services_changed(WATCH_WALLPAPER);
    lua_pushboolean(L, true);
    return 1;
}

static int wallpaper_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2), *value = NULL;
    script_reads(L, WATCH_WALLPAPER);
    if (strcmp(key, "path") == 0) {
        value = w.path;
    } else if (strcmp(key, "mode") == 0) {
        value = "fill";
    } else if (strcmp(key, "backend") == 0) {
        value = w.skwd ? "skwd" : "callia";
    } else {
        if (!w.wanted) {
            w.wanted = true;
            decode();
        }
        if (strcmp(key, "image") == 0)
            value = w.image;
        else if (strcmp(key, "soft") == 0)
            value = w.soft;
        else if (strcmp(key, "map") == 0)
            value = w.image ? w.map : NULL;
        else if (strcmp(key, "video") == 0) /* Played over the image, its poster frame. */
            value = w.path && w.image && video_is(w.path) ? w.path : NULL;
        else
            return luaL_error(L, "wallpaper has path, image, video, soft, map, mode and backend, not %s", key);
    }
    lua_pushstring(L, value); /* nil for NULL. */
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
