/* The wallpaper: which one it is, followed and set. picker.conf's
   [wallpaper] backend says who draws it:

     callia  callia-picker itself: apps/wallpaper.lua, under the windows. The
             choice is kept in ~/.local/state/callia-picker/wallpaper. Plasma
             is given the same picture, for when callia isn't running.
             With displays = separate a display can have its own, kept there
             too; the others show the shared one.
     skwd    skwd: set with `skwd-helm apply`, and followed in its state,
             ~/.cache/skwd-wall-v2/last-wallpaper.json.
     plasma  Plasma, with the wallpaper plugin in plasma/: under its icons and
             selection, which callia's covers. The choice is kept as callia's
             and handed to the plugin as its configuration.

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

/* A decoded wallpaper: itself, its subject's map and it very blurred (for
   frosted glass), as images. Displays showing the same one share it. */
struct full {
    char *path, *image, *map, *soft;
    int refs;
};

/* What a display shows; the first, without a name, is the shared one: what
   every display without its own has. */
struct picture {
    char *display;
    char *path; /* Absolute; NULL for none. */
    bool wanted; /* Something read the picture itself: decode it, and each after. */
    struct full *now, *before; /* before is kept for a transition. */
    char *decoding; /* The path the worker decodes. */
};

enum { DISPLAYS = 16 };

static struct {
    bool started, skwd; /* skwd: the backend. */
    bool plasma;        /* The backend: Plasma's plugin. */
    bool pause;         /* [wallpaper] pause, for the plugin. */
    bool separate;      /* [wallpaper] displays: each its own, where one is set. */
    char *path;         /* The shared one. */
    struct own {
        char *display, *path;
    } own[DISPLAYS];
    int own_count;
    char *state;
    DeskWatch watch;
    struct picture pictures[1 + DISPLAYS];
    int count;
} w = {.watch = {.fd = -1}, .count = 1};

static bool same(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

static void replace(char **text, const char *with)
{
    char *copy = with ? strdup(with) : NULL;
    free(*text);
    *text = copy;
}

static void full_drop(struct full **slot)
{
    struct full *full = *slot;
    *slot = NULL;
    if (!full || --full->refs > 0)
        return;
    char **images[] = {&full->image, &full->map, &full->soft};
    for (size_t i = 0; i < sizeof images / sizeof *images; ++i) {
        if (*images[i])
            render_image_drop(*images[i]);
        free(*images[i]);
    }
    free(full->path);
    free(full);
}

static void take(struct picture *p, struct full *full)
{
    free(p->decoding);
    p->decoding = NULL;
    if (p->now == full)
        return;
    ++full->refs;
    full_drop(&p->before);
    p->before = p->now;
    p->now = full;
}

static void decode(struct picture *p)
{
    if (!p->wanted || !p->path || (p->decoding && strcmp(p->decoding, p->path) == 0))
        return;
    bool going = false;
    for (int i = 0; i < w.count; ++i) {
        struct picture *other = &w.pictures[i];
        if (other == p)
            continue;
        if (other->decoding && strcmp(other->decoding, p->path) == 0) {
            going = true;
        } else if (other->now && strcmp(other->now->path, p->path) == 0) {
            take(p, other->now);
            return;
        }
    }
    replace(&p->decoding, p->path);
    if (!going)
        gallery_decode(p->path);
}

static void decoded(const char *path, const char *image, const char *map, const char *soft, const char *error)
{
    if (!image)
        fprintf(stderr, "callia-picker: the wallpaper %s: %s\n", path, error ? error : "can't decode it");
    struct full *full = image ? calloc(1, sizeof *full) : NULL;
    if (full) {
        *full = (struct full){strdup(path), strdup(image), map ? strdup(map) : NULL, soft ? strdup(soft) : NULL, 1};
        if (!full->path || !full->image)
            full_drop(&full);
    }
    bool changed = false;
    for (int i = 0; i < w.count; ++i) {
        struct picture *p = &w.pictures[i];
        if (!p->decoding || strcmp(path, p->decoding) != 0)
            continue;
        if (full) {
            take(p, full);
            changed = true;
        } else {
            replace(&p->decoding, NULL);
        }
    }
    full_drop(&full); /* Superseded while it decoded, nothing else holds it. */
    if (changed)
        services_changed(WATCH_WALLPAPER);
}

/* A display's own wallpaper, or NULL. */
static const char *own_path(const char *display)
{
    for (int i = 0; display && i < w.own_count; ++i) {
        if (strcmp(w.own[i].display, display) == 0)
            return w.own[i].path;
    }
    return NULL;
}

static const char *path_for(const char *display)
{
    const char *own = w.separate && !w.skwd ? own_path(display) : NULL;
    return own ? own : w.path;
}

static void own_remove(const char *display)
{
    for (int i = 0; i < w.own_count; ++i) {
        if (strcmp(w.own[i].display, display) != 0)
            continue;
        free(w.own[i].display);
        free(w.own[i].path);
        w.own[i] = w.own[--w.own_count];
        return;
    }
}

static void own_clear(void)
{
    while (w.own_count)
        own_remove(w.own[0].display);
}

static int own_set(const char *display, const char *path)
{
    char *name = strdup(display), *copy = strdup(path);
    if (!name || !copy) {
        free(name);
        free(copy);
        return ENOMEM;
    }
    own_remove(display);
    if (w.own_count == DISPLAYS) /* Long unplugged, most likely. */
        own_remove(w.own[0].display);
    w.own[w.own_count++] = (struct own){name, copy};
    return 0;
}

/* Every display's picture again, after a change. */
static void resolve(void)
{
    for (int i = 0; i < w.count; ++i) {
        struct picture *p = &w.pictures[i];
        const char *path = path_for(p->display);
        if (same(path, p->path))
            continue;
        replace(&p->path, path);
        if (p->now && same(p->now->path, path))
            replace(&p->decoding, NULL); /* Back to the one that's still there. */
        else
            decode(p);
    }
    services_changed(WATCH_WALLPAPER);
}

/* The picture of a display: a new one starts from what the shared one shows. */
static int picture_of(const char *display)
{
    if (!display || !display[0])
        return 0;
    for (int i = 1; i < w.count; ++i) {
        if (strcmp(w.pictures[i].display, display) == 0)
            return i;
    }
    char *name = w.count <= DISPLAYS ? strdup(display) : NULL;
    if (!name)
        return 0;
    struct picture *p = &w.pictures[w.count];
    *p = (struct picture){.display = name};
    replace(&p->path, path_for(display));
    if (w.pictures[0].now) {
        p->now = w.pictures[0].now;
        ++p->now->refs;
    }
    return w.count++;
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

/* Our own state: the shared wallpaper's path, then for each display with its
   own its name and that one's path, with a NUL between any two. (A version
   that knows only the first stops at the NUL.) */
static bool read_own(void)
{
    static char text[(1 + DISPLAYS) * (PATH_MAX + 64)];
    FILE *file = w.state ? fopen(w.state, "r") : NULL;
    if (!file)
        return false;
    size_t length = fread(text, 1, sizeof text - 1, file);
    fclose(file);
    text[length] = 0;
    if (text[0] != '/')
        return true;
    replace(&w.path, text);
    own_clear();
    const char *end = text + length, *at = text + strlen(text) + 1;
    while (at < end) {
        const char *display = at, *path = display + strlen(display) + 1;
        if (path >= end)
            break;
        if (display[0] && path[0] == '/')
            own_set(display, path);
        at = path + strlen(path) + 1;
    }
    return true;
}

static void read_state(void)
{
    if (!w.skwd && read_own())
        return;
    /* skwd's; or never set here: what skwd had, when it was there. */
    char *state = skwd_state(), *path = read_skwd(state);
    free(state);
    if (path) {
        free(w.path);
        w.path = path;
    }
}

static int save(void)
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
    fputs(w.path, atomic.file); /* No newline: a name may end in one. */
    for (int i = 0; i < w.own_count; ++i)
        fprintf(atomic.file, "%c%s%c%s", 0, w.own[i].display, 0, w.own[i].path);
    error = desk_atomic_commit(&atomic, true);
    desk_atomic_abort(&atomic);
    return error;
}

/* The text as a JavaScript string. */
static void js_string(FILE *out, const char *text)
{
    fputc('"', out);
    for (const unsigned char *c = (const unsigned char *)(text ? text : ""); *c; ++c) {
        if (*c < 0x20 || *c == '"' || *c == '\\')
            fprintf(out, "\\u%04x", *c);
        else
            fputc(*c, out);
    }
    fputc('"', out);
}

/* Have Plasma's desktops, on every display, show what's chosen with the
   plugin; or, leaving it (back), with Plasma's own again. */
static int plasma_tell(bool back)
{
    char *script = NULL;
    size_t size;
    FILE *out = open_memstream(&script, &size);
    if (!out)
        return errno;
    fputs("for (const d of desktops()) {", out);
    if (back) {
        fputs("if (d.wallpaperPlugin !== 'org.callia.wallpaper') continue; d.wallpaperPlugin = 'org.kde.image';", out);
        if (w.path && !video_is(w.path)) {
            fputs("d.currentConfigGroup = ['Wallpaper', 'org.kde.image', 'General']; d.writeConfig('Image', ", out);
            js_string(out, w.path);
            fputs(");", out);
        }
    } else {
        fputs("d.wallpaperPlugin = 'org.callia.wallpaper';"
              "d.currentConfigGroup = ['Wallpaper', 'org.callia.wallpaper', 'General'];"
              "d.writeConfig('Own', JSON.stringify({", out);
        for (int i = 0; w.separate && i < w.own_count; ++i) {
            js_string(out, w.own[i].display);
            fputc(':', out);
            js_string(out, w.own[i].path);
            fputc(',', out);
        }
        fprintf(out, "})); d.writeConfig('Pause', %s); d.writeConfig('Shared', ", w.pause ? "true" : "false");
        js_string(out, w.path);
        fputs(");", out);
    }
    fputs("d.reloadConfig(); }", out);
    if (fclose(out) != 0 || !script) {
        free(script);
        return ENOMEM;
    }
    char *argv[] = {"busctl", "--user", "--quiet", "call", "org.kde.plasmashell", "/PlasmaShell",
                    "org.kde.PlasmaShell", "evaluateScript", "s", script, NULL};
    int error = desk_spawn(argv, NULL, NULL);
    if (error)
        fprintf(stderr, "callia-picker: can't tell Plasma the wallpaper: busctl: %s\n", strerror(error));
    free(script);
    return error;
}

/* path on one display, or on all of them (NULL), those with their own too. */
static int apply(const char *path, const char *display)
{
    if (w.skwd) {
        char *argv[] = {"skwd-helm", "apply", (char *)path, NULL};
        int error = desk_spawn(argv, NULL, NULL);
        if (!error)
            replace(&w.path, path);
        return error;
    }
    read_state(); /* Another app may have set a display's just now. */
    int error = 0;
    if (display)
        error = own_set(display, path);
    else
        own_clear();
    if (!display || !w.path)
        replace(&w.path, path);
    if (error || (error = w.path ? save() : ENOMEM) != 0) {
        read_state();
        return error;
    }
    if (w.plasma) {
        plasma_tell(false);
        return 0;
    }
    /* What draws it, unless it's running: a second one ends at once. */
    app_spawn("wallpaper", NULL);
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    if (!display && desktop && strstr(desktop, "KDE") && !video_is(path)) { /* It sets every display's. */
        char *argv[] = {"plasma-apply-wallpaperimage", (char *)path, NULL};
        desk_spawn(argv, NULL, NULL); /* Not there: nothing lost. */
    }
    return 0;
}

struct config {
    bool skwd, plasma, pause, separate;
};

static void config_entry(void *data, const char *section, const char *key, const char *value, int line)
{
    struct config *config = data;
    if (!key || strcmp(section, "wallpaper") != 0)
        return;
    if (strcmp(key, "backend") == 0) {
        if (strcmp(value, "skwd") == 0 || strcmp(value, "callia") == 0 || strcmp(value, "plasma") == 0) {
            config->skwd = strcmp(value, "skwd") == 0;
            config->plasma = strcmp(value, "plasma") == 0;
        } else {
            fprintf(stderr, "callia-picker: picker.conf:%d: backend is callia, plasma or skwd\n", line);
        }
    } else if (strcmp(key, "pause") == 0) {
        config->pause = strcmp(value, "never") != 0;
    } else if (strcmp(key, "displays") == 0) {
        if (strcmp(value, "separate") == 0 || strcmp(value, "same") == 0)
            config->separate = strcmp(value, "separate") == 0;
        else
            fprintf(stderr, "callia-picker: picker.conf:%d: displays is same or separate\n", line);
    }
}

static struct config config_read(void)
{
    struct config config = {.pause = true};
    char *conf = NULL;
    if (callia_config_directory && asprintf(&conf, "%s/picker.conf", callia_config_directory) >= 0) {
        desk_ini_load(conf, config_entry, &config);
        free(conf);
    }
    return config;
}

static void follow(void)
{
    read_state();
    resolve();
}

/* The service */

static void backend_open(struct config config)
{
    desk_watch_close(&w.watch);
    free(w.state);
    w.skwd = config.skwd;
    w.plasma = config.plasma;
    w.pause = config.pause;
    w.separate = config.separate;
    w.state = w.skwd ? skwd_state() : own_state();
    if (w.state)
        desk_watch_open(&w.watch, w.state);
    follow();
}

void wallpaper_start(void)
{
    gallery_start(decoded);
    w.started = true;
    backend_open(config_read());
}

/* picker.conf changed. */
void wallpaper_reload(void)
{
    if (!w.started)
        return;
    struct config config = config_read();
    bool was = w.plasma, changed = config.plasma != was || config.pause != w.pause || config.separate != w.separate;
    if (config.skwd != w.skwd) {
        backend_open(config);
    } else if (changed) {
        w.plasma = config.plasma;
        w.pause = config.pause;
        w.separate = config.separate;
        resolve();
    }
    /* Each app that's open says so: it's the same each time. */
    if (changed && (was || w.plasma))
        plasma_tell(!w.plasma);
}

void wallpaper_stop(void)
{
    desk_watch_close(&w.watch);
    gallery_stop();
    for (int i = 0; i < w.count; ++i) {
        struct picture *p = &w.pictures[i];
        full_drop(&p->now);
        full_drop(&p->before);
        free(p->display);
        free(p->path);
        free(p->decoding);
        *p = (struct picture){0};
    }
    w.count = 1;
    own_clear();
    free(w.path);
    free(w.state);
    w.path = w.state = NULL;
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

/* wallpaper.set(path [, display]): true, or false and why. On that display
   alone; without one on all, those with their own too. */
static int wallpaper_set(lua_State *L)
{
    const char *display = luaL_optstring(L, 2, NULL);
    if (display && (!display[0] || w.skwd || !w.separate))
        display = NULL;
    char *expanded = desk_expand_home(luaL_checkstring(L, 1));
    char *path = expanded ? realpath(expanded, NULL) : NULL;
    int error = path ? apply(path, display) : errno;
    free(expanded);
    free(path);
    if (error) {
        lua_pushboolean(L, false);
        lua_pushstring(L, error == ENOENT ? w.skwd ? "no such file, or skwd-helm isn't installed" : "no such file" : strerror(error));
        return 2;
    }
    resolve();
    lua_pushboolean(L, true);
    return 1;
}

/* wallpaper.unset(display): the shared one there again. */
static int wallpaper_unset(lua_State *L)
{
    const char *display = luaL_checkstring(L, 1);
    if (!w.skwd) {
        read_state();
        if (own_path(display)) {
            own_remove(display);
            int error = save();
            if (error)
                fprintf(stderr, "callia-picker: can't save the wallpaper: %s\n", strerror(error));
            if (w.plasma)
                plasma_tell(false);
        }
        resolve();
    }
    return 0;
}

/* wallpaper.own(display): its own one's path, or nil. */
static int wallpaper_own(lua_State *L)
{
    const char *display = luaL_optstring(L, 1, NULL);
    script_reads(L, WATCH_WALLPAPER);
    lua_pushstring(L, w.separate && !w.skwd ? own_path(display) : NULL);
    return 1;
}

static int picture_index(lua_State *L)
{
    struct picture *p = &w.pictures[lua_tointeger(L, lua_upvalueindex(1))];
    const char *key = luaL_checkstring(L, 2), *value = NULL;
    script_reads(L, WATCH_WALLPAPER);
    if (strcmp(key, "path") == 0) {
        value = p->path;
    } else if (strcmp(key, "mode") == 0) {
        value = "fill";
    } else if (strcmp(key, "backend") == 0) {
        value = w.skwd ? "skwd" : w.plasma ? "plasma" : "callia";
    } else if (strcmp(key, "separate") == 0) {
        lua_pushboolean(L, w.separate && !w.skwd);
        return 1;
    } else {
        if (!p->wanted) {
            p->wanted = true;
            if (!p->now || !same(p->now->path, p->path))
                decode(p);
        }
        const struct full *now = p->now;
        if (strcmp(key, "image") == 0)
            value = now ? now->image : NULL;
        else if (strcmp(key, "soft") == 0)
            value = now ? now->soft : NULL;
        else if (strcmp(key, "map") == 0)
            value = now ? now->map : NULL;
        else if (strcmp(key, "video") == 0) /* Played over the image, its poster frame. */
            value = now && video_is(now->path) ? now->path : NULL;
        else
            return luaL_error(L, "wallpaper has path, image, video, soft, map, mode, separate and backend, not %s", key);
    }
    lua_pushstring(L, value); /* nil for NULL. */
    return 1;
}

static void push_picture_index(lua_State *L, int picture)
{
    lua_newtable(L);
    lua_pushinteger(L, picture);
    lua_pushcclosure(L, picture_index, 1);
    lua_setfield(L, -2, "__index");
}

/* wallpaper.on(display): path, image, video, soft, map and mode of what that
   display shows; the shared one's for nil. */
static int wallpaper_on(lua_State *L)
{
    lua_newtable(L);
    push_picture_index(L, picture_of(luaL_optstring(L, 1, NULL)));
    lua_setmetatable(L, -2);
    return 1;
}

void wallpaper_lua(lua_State *L)
{
    static const luaL_Reg functions[] = {{"set", wallpaper_set},     {"unset", wallpaper_unset},
                                         {"own", wallpaper_own}, {"on", wallpaper_on},
                                         {NULL, NULL}};
    lua_newtable(L);
    luaL_setfuncs(L, functions, 0);
    gallery_lua(L);
    push_picture_index(L, 0);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "wallpaper");
}
