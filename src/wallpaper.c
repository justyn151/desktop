/* The wallpaper skwd shows: its path followed in skwd's own state
   (~/.cache/skwd-wall-v2/last-wallpaper.json, replaced on every change),
   decoded on gallery.c's worker for previews, and set with `skwd-helm
   apply`. Nothing here draws it on the desktop: skwd does. To work with
   another wallpaper program, change state_path, read_state and apply. */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <errno.h>
#include <lua.h>
#include <lauxlib.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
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

/* skwd */

static char *state_path(void)
{
    const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    char *path = NULL;
    int length = cache && cache[0] == '/' ? asprintf(&path, "%s/skwd-wall-v2/last-wallpaper.json", cache)
                 : home && home[0]        ? asprintf(&path, "%s/.cache/skwd-wall-v2/last-wallpaper.json", home)
                                          : -1;
    return length < 0 ? NULL : path;
}

/* "path" of the one flat JSON object in the file, or NULL. */
static char *read_state(void)
{
    char text[16384];
    FILE *file = w.state ? fopen(w.state, "r") : NULL;
    if (!file)
        return NULL;
    text[fread(text, 1, sizeof text - 1, file)] = 0;
    fclose(file);
    char *at = strstr(text, "\"path\"");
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

static int apply(const char *path)
{
    char *argv[] = {"skwd-helm", "apply", (char *)path, NULL};
    return desk_spawn(argv, NULL, NULL);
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

void wallpaper_start(void)
{
    gallery_start(decoded);
    w.state = state_path();
    if (w.state)
        desk_watch_open(&w.watch, w.state);
    follow();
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
        lua_pushstring(L, error == ENOENT ? "no such file, or skwd-helm isn't installed" : strerror(error));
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
            return luaL_error(L, "wallpaper has path, image, video, soft, map and mode, not %s", key);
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
