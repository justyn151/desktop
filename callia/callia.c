#define _GNU_SOURCE
#include "callia.h"

#include <dirent.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <math.h>
#include <png.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <linux/input-event-codes.h>
#include <wayland-client.h>

#include "cursor-shape-v1-client-protocol.h"
#include "desk.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

/* Touchpad scrolling: this many logical pixels are one step. */
#define SCROLL_STEP 40.0
/* The deepest a pointer path goes. */
#define MAX_PATH 128

/* How long the error panel stays, and how long it takes to fade at the end. */
#define ERRORS_SECONDS 5.0
#define ERRORS_FADE 0.25

/* The shipped components, from shell/. */
static const struct {
    const char *name;
    const unsigned char *bytes;
    size_t size;
} shipped[] = {
#include "default-shell.h"
};

/* The annotations for lua-language-server, from types/. */
static const struct {
    const char *name;
    const unsigned char *bytes;
    size_t size;
} type_files[] = {
#include "types-lua.h"
};

struct output {
    struct wl_list link;
    struct wl_output *wl_output;
    uint32_t global;
    char *name;
    bool ready; /* Its first done event has come: surfaces may go on it. */
    struct zxdg_output_v1 *xdg;
    int logical_width, logical_height; /* 0 until xdg-output says. */
};

struct component;

struct surface {
    struct wl_list link;
    struct component *component;
    struct output *output; /* NULL: the compositor's choice. */
    DeskWindow window;
    RenderTarget *target;
    int width, height, exclusive; /* What was asked of the compositor. */
    int margin[4];                /* Its margin, as its own build gave it (each output's can differ). */
    int input;                    /* INPUT_*, as last set. */
    uint64_t input_shape;         /* INPUT_SHAPE: a hash of the region last set. */
    bool closed;
    bool closing;                 /* Its exit has played: close it from the loop. */
    /* Its own build, for its output; root NULL for the error panel, which
       draws the component's. */
    Tree tree;
    AnimStore *anims;
    Widgets *widgets;  /* Its Inputs' text, scroll offsets, slides and ghosts. */
    uint32_t keyboard; /* The keyboard interactivity asked for. */
    /* The pointer: the widgets under it, and whether a button is held. */
    uint64_t *hovered;
    size_t hovered_count;
    bool hover_styled; /* One of hovered changes its look on hover. */
    bool rows_wanted;  /* A Scroll of items scrolled past its rows: build again. */
    bool pressed;
    /* Popups: a Popup in the tree shows in a surface of its own, built
       with its parent's build and sharing its handlers. */
    struct surface *parent; /* A popup's surface; NULL for any other. */
    struct surface *popup;  /* Its popup, while one is open. */
    uint64_t popup_key;     /* A popup's Popup widget. */
    bool passive;           /* A popup only shown (a tooltip): no grab, no keyboard, no input. */
    bool hover;             /* ... but with the pointer: a hover card. */
    DeskPopupPlace place;   /* Where it was put. */
    bool leaving;           /* A popup playing its exit. */
    bool stand_in;          /* Reopened passive to play its exit: see popup_stand_in. */
    bool focus_shown;       /* Tab moved the focus: it looks hovered until the pointer moves. */
    char *show_wanted;      /* callia.show: scrolled into view once it can be. */
    int show_tries;         /* Frames it has been waited for. */
    struct livia_cover_v1 *cover; /* A Layer with cover: whether windows are over it. */
    int covered;            /* screen.covered: 1, 0, or -1 not known. */
    int built_w, built_h;   /* On no output and filling it: the size screen gave its last build. */
};

struct component {
    struct wl_list link;
    char *name; /* "bar.lua"; "" for the error panel. */
    char *path;
    Script *script;     /* NULL until the file first runs; the error panel has none. */
    KeepStore *keep;    /* callia.keep's values, across reloads. */
    AnimStore *anims;   /* The error panel's; a script's surfaces have their own. */
    Tree tree;          /* The last build that worked, for no output in particular: its Layer settings
                           decide the surfaces. root NULL when none has. */
    char *error;        /* What's wrong now, or NULL. */
    bool runtime_error; /* error came from a callback, not from loading or building. */
    char *last_error;   /* The last error shown, so the same one doesn't pop up again. */
    bool surface_failed; /* A surface's build failed in the latest change. */
    size_t fd_at, fd_count; /* Its script's slice of the loop's pollfds. */
    const char *embedded; /* Run in place of path's file: the greeter's fallback theme. */
    size_t embedded_size;
    struct wl_list surfaces;
};

static struct {
    struct wl_display *display;
    struct wl_registry *registry;
    DeskGlobals globals;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct zxdg_output_manager_v1 *xdg_output_manager;
    struct wl_list outputs;
    struct wl_list components;
    struct component errors; /* The panel listing failed components. */
    double errors_until;     /* When it goes; 0 while it isn't shown. */
    bool errors_new;         /* Something new failed since the panel was last built. */
    bool errors_changed;     /* The list of errors changed: build the panel again. */
    Node *errors_track, *errors_left; /* Its countdown: the track, and what's left of it. */

    char *directory;
    /* callia app NAME: the app's file ("settings.lua"), its directory
       (DIRECTORY/apps) and the watch on it. */
    char *app_file, *app_directory;
    int app_watch;
    char *lib_directory; /* DIRECTORY/lib: a change there reloads everything. */
    int lib_watch;
    int inotify;
    char *palette_path;
    DeskWatch palette_watch;
    Theme theme;
    time_t second; /* The wall clock's second and minute at the last tick. */
    long minute;
    struct pollfd *fds;
    size_t fd_capacity;

    struct wl_seat *seat;
    uint32_t seat_global;
    struct wp_cursor_shape_manager_v1 *cursor_manager;
    struct {
        struct wl_pointer *pointer;
        struct wp_cursor_shape_device_v1 *cursor;
        uint32_t serial; /* The enter's, for setting the cursor. */
        bool swallow;    /* The press closed a popup: its release does nothing. */
        struct surface *focus;
        float x, y;
        int shape;
        bool held;              /* A button is down. */
        bool has_target;
        uint64_t target;        /* The widget it went down on, with on_click or on_press. */
        struct surface *target_surface;
        bool dragging;          /* The press went to a widget with on_drag: target is it. */
        bool discrete;          /* This frame's scrolling came in wheel steps. */
        int steps[2];           /* Vertical, horizontal. */
        int value120[2];        /* Partial wheel steps. */
        double distance[2];     /* Touchpad scrolling not yet a step. */
        double pixels[2];       /* This frame's scrolling in pixels, for Scroll. */
        bool stopped;           /* The fingers lifted this frame. */
    } pointer;
    struct {
        struct wl_keyboard *keyboard;
        DeskKeyboard xkb;
        DeskRepeat repeat;
        struct surface *focus;
    } keyboard;
    uint32_t input_serial; /* The last press of a button or key: a popup grabs with it. */
    /* callia.conf's [font]: fontconfig patterns, families in order of
       preference; glyphs none of them has (Japanese, Korean, …) come from
       whatever fontconfig finds. */
    struct fonts {
        char sans[256], mono[256];
    } fonts;
    struct look {
        bool glass;
        bool compositor_blur; /* The compositor blurs behind callia's surfaces (livia's [effects] blur). */
        bool reduced_motion; /* Movement without bounce; shapes and panels fade instead. */
        float tint, blur, opacity, roundness;
        uint32_t danger;
        int mode;              /* MODE_DARK, MODE_LIGHT or MODE_AUTO. */
        int light_at, dark_at; /* Minutes into the day when auto turns light, and dark; -1: the sun's. */
    } look;
    int applied_mode; /* -1, or what the portal was last told: 1 dark, 0 light. */
    uint64_t sections; /* A hash of callia.conf's other sections: the components' own. */
    bool running;
    int status; /* What callia exits with, when the loop ends on its own (the greeter's fallback failing). */
} callia;

#define DEFAULT_SANS "Google Sans Flex,Roboto Flex,Nunito,Rounded Mplus 1c,NanumGothic,Noto Sans CJK JP,Noto Sans"
#define DEFAULT_MONO "JetBrains Mono,monospace"
enum { MODE_DARK, MODE_LIGHT, MODE_AUTO };
#define DANGER_UNSET 0xffffffffu /* [style] danger left out: Material's error. */
#define DEFAULT_LOOK                                                                                                   \
    ((struct look){.glass = true, .tint = 0.32f, .blur = 0.35f, .opacity = 0.97f, .roundness = 1, .danger = DANGER_UNSET, \
                   .mode = MODE_DARK, .light_at = -1, .dark_at = -1})

static const DeskPalette fallback_palette = {{
    0x1e1e2e, 0xcdd6f4, 0x89b4fa, 0xf9e2af, 0x6c7086, 0x45475a, 0xcdd6f4, 0x89b4fa, 0x313244, 0xf38ba8,
}};

bool callia_app;
char **callia_app_args;
int callia_app_arg_count;
const char *callia_lib_directory;
const char *callia_config_directory;

/* The time zone's place, from tzdata's zone1970.tab: the zone TZ names,
   or /etc/localtime's. False when it isn't known. */
static bool zone_place(double *latitude, double *longitude)
{
    char zone[256] = "";
    const char *tz = getenv("TZ");
    if (tz && *tz) {
        snprintf(zone, sizeof zone, "%s", tz[0] == ':' ? tz + 1 : tz);
    } else {
        char link[PATH_MAX];
        ssize_t n = readlink("/etc/localtime", link, sizeof link - 1);
        if (n <= 0)
            return false;
        link[n] = 0;
        const char *at = strstr(link, "zoneinfo/");
        if (!at)
            return false;
        snprintf(zone, sizeof zone, "%s", at + 9);
    }
    /* zone1970.tab, then zone.tab, which still lists the zones the first
       folds into others (Europe/Oslo). */
    static const char *const tables[] = {"/usr/share/zoneinfo/zone1970.tab", "/usr/share/zoneinfo/zone.tab"};
    bool found = false;
    for (size_t t = 0; t < 2 && !found; ++t) {
        FILE *table = fopen(tables[t], "r");
        if (!table)
            continue;
        char line[512];
        while (!found && fgets(line, sizeof line, table)) {
            char codes[64], place[32], name[256];
            if (line[0] == '#' || sscanf(line, "%63s %31s %255s", codes, place, name) != 3 || strcmp(name, zone) != 0)
                continue;
            /* ±DDMM±DDDMM or ±DDMMSS±DDDMMSS. */
            char *split = strpbrk(place + 1, "+-");
            if (!split)
                break;
            size_t lat_digits = (size_t)(split - place - 1), lon_digits = strlen(split + 1);
            if ((lat_digits != 4 && lat_digits != 6) || (lon_digits != 5 && lon_digits != 7))
                break;
            double parts[2];
            const char *fields[2] = {place, split};
            size_t degrees[2] = {2, 3}, digits[2] = {lat_digits, lon_digits};
            for (int k = 0; k < 2; ++k) {
                const char *f = fields[k] + 1;
                double v = 0;
                for (size_t d = 0; d < degrees[k]; ++d)
                    v = v * 10 + (f[d] - '0');
                v += ((f[degrees[k]] - '0') * 10 + (f[degrees[k] + 1] - '0')) / 60.0;
                if (digits[k] == degrees[k] + 4)
                    v += ((f[degrees[k] + 2] - '0') * 10 + (f[degrees[k] + 3] - '0')) / 3600.0;
                parts[k] = fields[k][0] == '-' ? -v : v;
            }
            *latitude = parts[0], *longitude = parts[1];
            found = true;
        }
        fclose(table);
    }
    return found;
}

/* Today's sunrise and sunset at the zone's place, in minutes into the local
   day (NOAA's approximation, within a few minutes). Polar day and night
   give 0 to 1440 and nothing. False without a place. */
static bool sun_times(const struct tm *local, int *rise, int *set)
{
    static bool looked, known;
    static double latitude, longitude;
    if (!looked) {
        looked = true;
        known = zone_place(&latitude, &longitude);
    }
    if (!known)
        return false;
    double gamma = 2 * M_PI / 365 * local->tm_yday;
    double eqtime = 229.18 * (0.000075 + 0.001868 * cos(gamma) - 0.032077 * sin(gamma) -
                              0.014615 * cos(2 * gamma) - 0.040849 * sin(2 * gamma));
    double decl = 0.006918 - 0.399912 * cos(gamma) + 0.070257 * sin(gamma) - 0.006758 * cos(2 * gamma) +
                  0.000907 * sin(2 * gamma) - 0.002697 * cos(3 * gamma) + 0.00148 * sin(3 * gamma);
    double lat = latitude * M_PI / 180;
    double cos_ha = cos(90.833 * M_PI / 180) / (cos(lat) * cos(decl)) - tan(lat) * tan(decl);
    if (cos_ha > 1) { /* The sun stays down. */
        *rise = *set = 0;
        return true;
    }
    if (cos_ha < -1) { /* It stays up. */
        *rise = 0, *set = 1440;
        return true;
    }
    double ha = acos(cos_ha) * 180 / M_PI, offset = local->tm_gmtoff / 60.0;
    *rise = (int)lround(fmod(720 - 4 * (longitude + ha) - eqtime + offset + 2880, 1440));
    *set = (int)lround(fmod(720 - 4 * (longitude - ha) - eqtime + offset + 2880, 1440));
    return true;
}

/* When auto turns light and dark today: [style] light and dark, or else
   sunrise and sunset, or else 07:00 and 19:00. */
static void mode_times(const struct tm *local, int *light_at, int *dark_at)
{
    int rise = 7 * 60, set = 19 * 60;
    sun_times(local, &rise, &set);
    *light_at = callia.look.light_at >= 0 ? callia.look.light_at : rise;
    *dark_at = callia.look.dark_at >= 0 ? callia.look.dark_at : set;
}

/* [style] mode now: auto is light from its light time to its dark time. */
static bool mode_dark(void)
{
    if (callia.look.mode != MODE_AUTO)
        return callia.look.mode == MODE_DARK;
    time_t now = time(NULL);
    struct tm local;
    if (!localtime_r(&now, &local))
        return true;
    int minute = local.tm_hour * 60 + local.tm_min, from, to;
    mode_times(&local, &from, &to);
    if (from == to)
        return to == 0; /* Polar night: never light. */
    bool light = from <= to ? minute >= from && minute < to : minute >= from || minute < to;
    return !light;
}

/* The portal's colour scheme follows the mode, through GNOME's setting,
   which xdg-desktop-portal-gtk reads: GTK, Qt, Firefox and Electron apps
   follow it. Only the shell sets it, and only when it changes. */
static void mode_announce(bool dark)
{
    if (callia_app || callia_greeter || callia.applied_mode == (int)dark)
        return;
    callia.applied_mode = dark;
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() != 0)
            _exit(0);
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, STDOUT_FILENO);
            dup2(null, STDERR_FILENO);
        }
        execlp("gsettings", "gsettings", "set", "org.gnome.desktop.interface", "color-scheme",
               dark ? "prefer-dark" : "prefer-light", (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static void theme_load(void)
{
    DeskPalette palette = fallback_palette;
    if (callia.palette_path && desk_palette_load(callia.palette_path, &palette) != 0)
        palette = fallback_palette;
    if (!callia.fonts.sans[0]) { /* --snapshot reads no callia.conf. */
        callia.fonts = (struct fonts){DEFAULT_SANS, DEFAULT_MONO};
        callia.look = DEFAULT_LOOK;
    }
    callia.theme.count = DESK_ROLE_COUNT;
    for (int i = 0; i < DESK_ROLE_COUNT; ++i) {
        callia.theme.rgb[i] = palette.rgb[i];
        callia.theme.names[i] = desk_role_name((enum desk_role)i);
    }
    /* Material's roles for the mode: wall's, or made here from the accent
       when the palette is from before wall wrote them. */
    bool dark = mode_dark();
    uint32_t roles[DESK_M3_ROLE_COUNT];
    if (!callia.palette_path || desk_scheme_load(callia.palette_path, dark, roles) != 0)
        desk_scheme(palette.rgb[DESK_ACCENT], DESK_SCHEME_TONAL_SPOT, dark, roles);
    for (int i = 0; i < DESK_M3_ROLE_COUNT; ++i) {
        if (i == DESK_M3_BACKGROUND || i == DESK_M3_ON_BACKGROUND)
            continue; /* theme.background is the palette's; Material's is its surface anyway. */
        callia.theme.rgb[callia.theme.count] = roles[i];
        callia.theme.names[callia.theme.count++] = desk_scheme_role_name((enum desk_scheme_role)i);
    }
    callia.theme.dark = dark;
    time_t now = time(NULL);
    struct tm local;
    int light_at = 7 * 60, dark_at = 19 * 60;
    if (localtime_r(&now, &local))
        mode_times(&local, &light_at, &dark_at);
    snprintf(callia.theme.light_at, sizeof callia.theme.light_at, "%02d:%02d", light_at / 60 % 24, light_at % 60);
    snprintf(callia.theme.dark_at, sizeof callia.theme.dark_at, "%02d:%02d", dark_at / 60 % 24, dark_at % 60);
    mode_announce(dark);
    callia.theme.glass = callia.look.glass;
    callia.theme.compositor_blur = callia.look.compositor_blur;
    callia.theme.reduced_motion = callia.look.reduced_motion;
    callia.theme.tint = callia.look.tint;
    callia.theme.blur = callia.look.blur;
    callia.theme.opacity = callia.look.opacity;
    callia.theme.roundness = callia.look.roundness;
    callia.theme.danger = callia.look.danger == DANGER_UNSET ? roles[DESK_M3_ERROR] : callia.look.danger;
    callia.theme.font = callia.fonts.mono;
    callia.theme.sans = callia.fonts.sans;
    callia.theme.font_size = 14;
    callia.theme.icon_font = "Material Symbols Rounded,Symbols Nerd Font Mono";
}

/* A Material role of the theme by name, such as "error". */
static Color role_color(const char *name)
{
    uint32_t rgb = 0xffffff;
    for (int i = 0; i < callia.theme.count; ++i) {
        if (strcmp(callia.theme.names[i], name) == 0) {
            rgb = callia.theme.rgb[i];
            break;
        }
    }
    return (Color){(rgb >> 16 & 0xff) / 255.0f, (rgb >> 8 & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1};
}

/* callia.conf, beside the components: [animation] speed and enabled,
   [font] sans and mono, [style] glass, tint, blur, opacity, roundness, danger.
   Any other section, such as [bar], is the components' own (lib/conf.lua
   reads it): callia only notices that it changed. */
struct config {
    double speed;
    bool enabled;
    struct fonts fonts;
    struct look look;
    uint64_t sections;
    bool share; /* [login] share: the wallpaper and colours copied for the login screen. */
};

bool callia_share_login = true;

static void hash_text(uint64_t *hash, const char *text)
{
    for (const char *c = text;; ++c) { /* FNV-1a, the terminator included. */
        *hash = (*hash ^ (unsigned char)*c) * 0x100000001b3ull;
        if (!*c)
            break;
    }
}

static bool config_fraction(const char *value, float low, float high, float *out)
{
    char *end;
    double v = strtod(value, &end);
    if (end == value || *end || !(v >= low && v <= high))
        return false;
    *out = (float)v;
    return true;
}

static void config_line(void *data, const char *section, const char *key, const char *value, int line)
{
    struct config *config = data;
    if (strcmp(section, "animation") != 0 && strcmp(section, "font") != 0 && strcmp(section, "style") != 0 &&
        strcmp(section, "login") != 0) {
        hash_text(&config->sections, section);
        hash_text(&config->sections, key ? key : "");
        hash_text(&config->sections, key ? value : "");
        return;
    }
    if (!key) {
        fprintf(stderr, "callia: callia.conf:%d: not a key = value line\n", line);
        return;
    }
    if (strcmp(section, "animation") == 0 && strcmp(key, "speed") == 0) {
        char *end;
        double speed = strtod(value, &end);
        if (*end || !(speed >= 0.05 && speed <= 20))
            fprintf(stderr, "callia: callia.conf:%d: speed is a number from 0.05 to 20\n", line);
        else
            config->speed = speed;
    } else if (strcmp(section, "animation") == 0 && strcmp(key, "enabled") == 0) {
        if (!desk_parse_bool(value, &config->enabled))
            fprintf(stderr, "callia: callia.conf:%d: enabled is true or false\n", line);
    } else if (strcmp(section, "animation") == 0 && strcmp(key, "springs") == 0) {
        /* Read by style.lua; hashed, so a change builds everything again. */
        if (strcmp(value, "expressive") != 0 && strcmp(value, "standard") != 0)
            fprintf(stderr, "callia: callia.conf:%d: springs is expressive or standard\n", line);
        hash_text(&config->sections, key);
        hash_text(&config->sections, value);
    } else if (strcmp(section, "animation") == 0 &&
               (strcmp(key, "opening") == 0 || strcmp(key, "travel") == 0 || strcmp(key, "morph") == 0 ||
                strcmp(key, "waves") == 0 || strcmp(key, "rolling") == 0)) {
        bool on;
        if (!desk_parse_bool(value, &on))
            fprintf(stderr, "callia: callia.conf:%d: %s is true or false\n", line, key);
        hash_text(&config->sections, key);
        hash_text(&config->sections, value);
    } else if (strcmp(section, "font") == 0 && (strcmp(key, "sans") == 0 || strcmp(key, "mono") == 0)) {
        char *field = strcmp(key, "sans") == 0 ? config->fonts.sans : config->fonts.mono;
        if (!*value || strlen(value) >= sizeof config->fonts.sans || strchr(value, ':'))
            fprintf(stderr, "callia: callia.conf:%d: %s is font families, as \"Inter, Noto Sans\"\n", line, key);
        else
            snprintf(field, sizeof config->fonts.sans, "%s", value);
    } else if (strcmp(section, "style") == 0 && strcmp(key, "reduced_motion") == 0) {
        if (!desk_parse_bool(value, &config->look.reduced_motion))
            fprintf(stderr, "callia: callia.conf:%d: reduced_motion is true or false\n", line);
    } else if (strcmp(section, "style") == 0 && strcmp(key, "compositor_blur") == 0) {
        if (!desk_parse_bool(value, &config->look.compositor_blur))
            fprintf(stderr, "callia: callia.conf:%d: compositor_blur is true or false\n", line);
    } else if (strcmp(section, "style") == 0 && strcmp(key, "glass") == 0) {
        if (!desk_parse_bool(value, &config->look.glass))
            fprintf(stderr, "callia: callia.conf:%d: glass is true or false\n", line);
    } else if (strcmp(section, "style") == 0 &&
               (strcmp(key, "tint") == 0 || strcmp(key, "blur") == 0 || strcmp(key, "opacity") == 0 ||
                strcmp(key, "roundness") == 0)) {
        bool round = strcmp(key, "roundness") == 0;
        float *field = round                        ? &config->look.roundness
                       : strcmp(key, "tint") == 0 ? &config->look.tint
                       : strcmp(key, "blur") == 0 ? &config->look.blur
                                                  : &config->look.opacity;
        if (!config_fraction(value, 0, round ? 2 : 1, field))
            fprintf(stderr, "callia: callia.conf:%d: %s is a number from 0 to %d\n", line, key, round ? 2 : 1);
    } else if (strcmp(section, "login") == 0 && strcmp(key, "share") == 0) {
        if (!desk_parse_bool(value, &config->share))
            fprintf(stderr, "callia: callia.conf:%d: share is true or false\n", line);
    } else if (strcmp(section, "style") == 0 && strcmp(key, "mode") == 0) {
        if (strcmp(value, "dark") == 0)
            config->look.mode = MODE_DARK;
        else if (strcmp(value, "light") == 0)
            config->look.mode = MODE_LIGHT;
        else if (strcmp(value, "auto") == 0)
            config->look.mode = MODE_AUTO;
        else
            fprintf(stderr, "callia: callia.conf:%d: mode is dark, light or auto\n", line);
    } else if (strcmp(section, "style") == 0 && (strcmp(key, "light") == 0 || strcmp(key, "dark") == 0)) {
        int hours, minutes;
        char tail;
        if (sscanf(value, "%d:%d%c", &hours, &minutes, &tail) != 2 || hours < 0 || hours > 23 || minutes < 0 ||
            minutes > 59)
            fprintf(stderr, "callia: callia.conf:%d: %s is a time, as 07:00\n", line, key);
        else
            *(strcmp(key, "light") == 0 ? &config->look.light_at : &config->look.dark_at) = hours * 60 + minutes;
    } else if (strcmp(section, "style") == 0 && strcmp(key, "danger") == 0) {
        unsigned rgb;
        char tail;
        if (sscanf(value, "#%6x%c", &rgb, &tail) != 1 || strlen(value) != 7)
            fprintf(stderr, "callia: callia.conf:%d: danger is a colour, as #d93a3f\n", line);
        else
            config->look.danger = rgb;
    } else {
        fprintf(stderr, "callia: callia.conf:%d: unknown setting [%s] %s\n", line, section, key);
    }
}

static void palette_changed(void);

static void config_load(void)
{
    struct config config = {.speed = 1, .enabled = true, .fonts = {DEFAULT_SANS, DEFAULT_MONO}, .look = DEFAULT_LOOK,
                            .sections = 0xcbf29ce484222325ull, .share = true};
    char *path = NULL;
    if (asprintf(&path, "%s/callia.conf", callia.directory) >= 0) {
        int error = desk_ini_load(path, config_line, &config);
        if (error && error != ENOENT)
            fprintf(stderr, "callia: %s: %s\n", path, strerror(error));
        free(path);
    }
    anim_settings(config.speed, config.enabled);
    bool changed = memcmp(&config.fonts, &callia.fonts, sizeof config.fonts) != 0 ||
                   config.look.glass != callia.look.glass || config.look.reduced_motion != callia.look.reduced_motion ||
                   config.look.tint != callia.look.tint ||
                   config.look.blur != callia.look.blur || config.look.opacity != callia.look.opacity || config.look.roundness != callia.look.roundness ||
                   config.look.danger != callia.look.danger || config.look.mode != callia.look.mode ||
                   config.look.light_at != callia.look.light_at || config.look.dark_at != callia.look.dark_at ||
                   config.sections != callia.sections;
    callia.fonts = config.fonts;
    callia.look = config.look;
    callia.sections = config.sections;
    if (config.share != callia_share_login) {
        callia_share_login = config.share;
        share_look(); /* Shared now, or taken back. */
    }
    if (gallery_blur(callia.look.blur))
        services_changed(WATCH_WALLPAPER); /* The glass's backdrop, blurred again under its name. */
    if (changed && callia.theme.count)
        palette_changed(); /* What reads theme builds again with the new fonts and look. */
}

/* Surfaces */

enum {
    ANCHOR_TOP = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP,
    ANCHOR_BOTTOM = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
    ANCHOR_LEFT = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
    ANCHOR_RIGHT = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
};

/* The size to ask for: 0 along an axis anchored on both sides (the
   compositor fills it), else the Layer's width or height, else the
   content's. Also the exclusive zone. Sizes are the built ones, not where
   an animation has them: surfaces aren't resized every frame. */
static void surface_request(const Tree *tree, int *width, int *height, int *exclusive)
{
    const LayerConfig *layer = &tree->layer;
    Node *root = tree->root;
    tree_restore_sizes(root);
    tree_layout(root, 0, 0, 1);
    bool fill_w = (layer->anchor & ANCHOR_LEFT) && (layer->anchor & ANCHOR_RIGHT);
    bool fill_h = (layer->anchor & ANCHOR_TOP) && (layer->anchor & ANCHOR_BOTTOM);
    *width = fill_w ? 0 : (int)ceilf(root->base_width >= 0 ? root->base_width : root->measured_w);
    *height = fill_h ? 0 : (int)ceilf(root->base_height >= 0 ? root->base_height : root->measured_h);
    if (!fill_w && *width < 1)
        *width = 1;
    if (!fill_h && *height < 1)
        *height = 1;
    *exclusive = layer->exclusive;
    if (layer->exclusive_auto) {
        /* A bar along an edge reserves its own thickness. */
        if (fill_w && !fill_h)
            *exclusive = *height;
        else if (fill_h && !fill_w)
            *exclusive = *width;
        else
            *exclusive = 0;
    }
}

static Tree *surface_tree(struct surface *surface)
{
    return surface->tree.root ? &surface->tree : &surface->component->tree;
}

static AnimStore *surface_anims(struct surface *surface)
{
    return surface->anims ? surface->anims : surface->component->anims;
}

static void set_error(struct component *component, const char *message, bool runtime);

/* On no output of its own (focused), anchored to every edge and configured:
   its size is the output's. An app's window too: its screen is the window,
   so a page can lay itself out by the window's width. */
static bool surface_fills(const struct surface *surface)
{
    uint32_t all = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                   ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    const Tree *tree = surface_tree((struct surface *)surface);
    return !surface->output && !surface->parent && surface->window.configured && surface->window.width > 0 &&
           surface->window.height > 0 && (tree->layer.window || (tree->layer.anchor & all) == all);
}

/* Lay the tree out where the next frame will draw it, now rather than at
   that frame: pointer events that come first (a wheel sends steps faster
   than frames) are tested against it. */
static bool surface_layout(struct surface *surface)
{
    Node *root = surface_tree(surface)->root;
    if (!root)
        return false;
    double scale = desk_window_scale(&surface->window), now = now_seconds();
    AnimStore *anims = surface_anims(surface);
    bool moving = anims && anim_apply(anims, root, now, scale);
    moving |= tree_waving(root); /* A travelling wave draws every frame. */
    if (surface->widgets)
        moving |= widgets_before_layout(surface->widgets, root, anims, now);
    float width = (float)surface->window.width, height = (float)surface->window.height;
    /* Sized by the compositor since it last built, on no output of its own:
       screen changed for it. */
    if (surface_fills(surface) && (surface->window.width != surface->built_w ||
                                   surface->window.height != surface->built_h) && surface->component->script) {
        surface->built_w = surface->window.width, surface->built_h = surface->window.height;
        script_touch(surface->component->script, WATCH_SCREEN);
    }
    tree_layout(root, width, height, scale);
    /* Before the compositor has given the surface its size, the layout is a
       stand-in (at the content's size, or none): where widgets are in it
       isn't where they were, so slides and travels don't start from it (the
       switcher's indicator flew in from the corner). */
    if (surface->widgets && surface->window.configured && width > 0 && height > 0) {
        int result = widgets_after_layout(surface->widgets, root, now, scale);
        if (result & WIDGETS_RELAYOUT) {
            tree_layout(root, width, height, scale);
            widgets_travel_again(surface->widgets, root);
        }
        moving |= result & WIDGETS_MOVING;
        if (result & WIDGETS_ROWS)
            surface->rows_wanted = true; /* Built on the loop's next turn, not in the middle of a frame. */
        if (surface->show_wanted) {
            /* A Scroll that has just appeared is laid out a frame later. */
            if (widgets_show_id(surface->widgets, surface_tree(surface), surface->show_wanted) ||
                ++surface->show_tries > 30) {
                free(surface->show_wanted);
                surface->show_wanted = NULL;
            }
            moving = true;
        }
    }
    return moving;
}

/* The exclusive zones callia's own surfaces reserve on an output (the
   bar's), but skip's, as the compositor counts them, margin included: top,
   right, bottom, left. */
static void output_zones(const struct output *output, const struct surface *skip, int zone[4])
{
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        struct surface *other;
        wl_list_for_each(other, &component->surfaces, link) {
            if (other == skip || other->parent || other->closed || other->exclusive <= 0)
                continue;
            if (other->output && other->output != output)
                continue;
            const Tree *t = surface_tree(other);
            uint32_t a = t->layer.anchor;
            bool l = a & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT, r = a & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
            bool tp = a & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, b = a & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
            int edge = tp && !b ? 0 : b && !tp ? 2 : l && !r ? 3 : r && !l ? 1 : -1;
            if (edge >= 0)
                zone[edge] += other->exclusive + t->layer.margin[edge];
        }
    }
}

/* Where the surface sits on its output: from its anchors, margins and
   size. False for a window or popup, or before the output has a size. */
static bool surface_position(const struct surface *surface, double *x, double *y, int *ow, int *oh,
                             const struct output **on)
{
    const struct output *output = surface->output;
    if (surface->parent || surface_tree((struct surface *)surface)->layer.window)
        return false; /* Where a window or popup is isn't known. */
    if (!output) { /* The compositor's choice: the first output that has a size. */
        struct output *any;
        wl_list_for_each(any, &callia.outputs, link) {
            if (any->logical_width > 0) {
                output = any;
                break;
            }
        }
    }
    if (!output || output->logical_width <= 0)
        return false;
    const Tree *tree = surface_tree((struct surface *)surface);
    uint32_t anchor = tree->layer.anchor;
    const int *margin = tree->layer.margin;
    *ow = output->logical_width, *oh = output->logical_height;
    /* A surface that keeps clear of others' exclusive zones is put in what's
       left. */
    int zone[4] = {0}; /* Top, right, bottom, left. */
    if (tree->layer.exclusive >= 0)
        output_zones(output, surface, zone);
    if (on)
        *on = output;
    int aw = *ow - zone[1] - zone[3], ah = *oh - zone[0] - zone[2];
    int w = surface->window.width, h = surface->window.height;
    bool left = anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT, right = anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    bool top = anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, bottom = anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
    *x = zone[3] + (left ? margin[3] : right ? aw - w - margin[1] : (aw - w) / 2.0);
    *y = zone[0] + (top ? margin[0] : bottom ? ah - h - margin[2] : (ah - h) / 2.0);
    return true;
}

/* For images placed on the screen (fit = "screen"). */
static void surface_place(struct surface *surface)
{
    double x, y;
    int ow, oh;
    if (surface_position(surface, &x, &y, &ow, &oh, NULL))
        render_set_screen(x, y, ow, oh);
    else
        render_set_screen(0, 0, 0, 0);
}

static const Node *node_with_id(const Node *node, const char *id)
{
    if (!node || node->ghost)
        return NULL;
    if (node->id && strcmp(node->id, id) == 0)
        return node;
    for (int i = 0; i < node->child_count; ++i) {
        const Node *found = node_with_id(node->children[i], id);
        if (found)
            return found;
    }
    return NULL;
}

/* callia.bounds: the widget with this id in the script's surface (the one
   the pointer is over, when it has several), on its output: x, y, width,
   height in logical pixels, as it was last laid out. */
bool component_bounds(const Script *script, const char *id, float out[11])
{
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        if (component->script != script)
            continue;
        const struct surface *best = NULL;
        const Node *node = NULL;
        struct surface *surface;
        wl_list_for_each(surface, &component->surfaces, link) {
            const Node *found = surface->parent ? NULL : node_with_id(surface->tree.root, id);
            if (found && (!best || surface->hovered_count > 0)) {
                best = surface, node = found;
                if (surface->hovered_count > 0)
                    break;
            }
        }
        double x, y;
        int ow, oh;
        const struct output *output = NULL;
        if (!node)
            return false;
        if (!surface_position(best, &x, &y, &ow, &oh, &output)) {
            /* A window: where it is isn't known, so where on it, and no output. */
            if (!surface_tree((struct surface *)best)->layer.window)
                return false;
            x = y = 0, ow = oh = 0, output = NULL;
        }
        out[0] = (float)x + node->x, out[1] = (float)y + node->y, out[2] = node->w, out[3] = node->h;
        out[4] = (float)ow, out[5] = (float)oh;
        int zone[4] = {0};
        if (output)
            output_zones(output, NULL, zone);
        out[6] = (float)zone[3], out[7] = (float)zone[0];
        out[8] = (float)(ow - zone[1] - zone[3]), out[9] = (float)(oh - zone[0] - zone[2]);
        out[10] = node->kind == NODE_SCROLL ? node->scroll_y : -1;
        return true;
    }
    return false;
}

/* Handlers are kept by the surface that built them: a popup's are its parent's. */
static const void *slot_of(const struct surface *surface)
{
    return surface->parent ? surface->parent : surface;
}

/* Every Popup under node taken out of its children, so it's neither laid
   out nor drawn there; the first is returned, with the widget it was in. */
static Node *popup_lift(Node *node, Node **anchor)
{
    Node *first = NULL;
    for (int i = 0; i < node->child_count;) {
        Node *child = node->children[i];
        if (child->popup && !child->ghost) {
            memmove(&node->children[i], &node->children[i + 1],
                    sizeof *node->children * (size_t)(node->child_count - i - 1));
            node->child_count--;
            if (!first)
                first = child, *anchor = node;
            continue;
        }
        Node *other = NULL;
        Node *inner = popup_lift(child, first ? &other : anchor);
        if (!first)
            first = inner;
        ++i;
    }
    return first;
}

static void surface_destroy(struct surface *surface);
static const DeskWindowListener popup_listener;

/* The keyboard a layer surface asks for: its Layer's, or all of it while
   a popup is open (opening: about to be), so keys reach the popup and
   Escape closes it. Committed now: a popup's grab keeps the keyboard
   where it is when the grab starts. */
static void surface_keyboard(struct surface *surface, bool opening)
{
    if (!surface->window.layer || surface->closing)
        return;
    const struct surface *popup = surface->popup;
    bool open = opening || (popup && !popup->passive && !popup->leaving && !popup->closing && !popup->closed);
    uint32_t want = open ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                         : (uint32_t)surface_tree(surface)->layer.keyboard;
    if (want != surface->keyboard) {
        surface->keyboard = want;
        zwlr_layer_surface_v1_set_keyboard_interactivity(surface->window.layer, want);
        if (surface->window.configured)
            wl_surface_commit(surface->window.surface);
    }
}

/* Where the popup goes: its size from its content, next to the widget
   it's in, or where the pointer was when it opened. */
static void popup_where(struct surface *popup, const Node *anchor, DeskPopupPlace *place)
{
    int width, height, exclusive;
    surface_request(&popup->tree, &width, &height, &exclusive);
    const Node *root = popup->tree.root;
    int offset = (int)lroundf(root->popup_offset);
    place->width = width, place->height = height;
    place->offset[0] = place->offset[1] = 0;
    if (root->popup_place == POPUP_POINTER) {
        place->place = DESK_PLACE_BELOW; /* rect stays where the pointer was. */
        place->offset[1] = 2;
        return;
    }
    place->rect[0] = (int)floorf(anchor->x), place->rect[1] = (int)floorf(anchor->y);
    place->rect[2] = (int)ceilf(anchor->x + anchor->w) - place->rect[0];
    place->rect[3] = (int)ceilf(anchor->y + anchor->h) - place->rect[1];
    place->place = root->popup_place;
    switch (root->popup_place) {
    case POPUP_BELOW: place->offset[1] = offset; break;
    case POPUP_ABOVE: place->offset[1] = -offset; break;
    case POPUP_RIGHT: place->offset[0] = offset; break;
    default: place->offset[0] = -offset; break;
    }
    /* Along the side: lined up with the widget's start, center or end. */
    if (root->popup_along) {
        bool across = root->popup_place == POPUP_BELOW || root->popup_place == POPUP_ABOVE;
        int room = across ? place->rect[2] - width : place->rect[3] - height;
        place->offset[across ? 0 : 1] = root->popup_along == 1 ? room / 2 : room;
    }
}

static void popup_free(struct surface *popup)
{
    tree_free(&popup->tree);
    anim_free(popup->anims);
    widgets_free(popup->widgets);
    free(popup);
}

static void surface_set_input(struct surface *surface, int input);

static void popup_open(struct surface *surface, const Node *node, const Node *anchor)
{
    struct surface *popup = calloc(1, sizeof *popup);
    if (!popup)
        return;
    wl_list_init(&popup->link);
    popup->component = surface->component;
    popup->output = surface->output;
    popup->covered = -1;
    popup->parent = surface;
    popup->popup_key = node->key;
    popup->input = INPUT_ALL;
    popup->passive = node->popup_passive;
    popup->hover = node->popup_hover;
    popup->widgets = widgets_new();
    popup->anims = anim_new(); /* New: it plays its enter. */
    if (!popup->widgets || !popup->anims || !tree_init(&popup->tree) ||
        !(popup->tree.root = tree_copy(&popup->tree, node))) {
        popup_free(popup);
        return;
    }
    widgets_built(popup->widgets, &popup->tree, NULL);
    anim_reconcile(popup->anims, popup->tree.root, now_seconds());
    if (node->popup_place == POPUP_POINTER) {
        bool here = callia.pointer.focus == surface;
        popup->place.rect[0] = here ? (int)callia.pointer.x : (int)(anchor->x + anchor->w / 2);
        popup->place.rect[1] = here ? (int)callia.pointer.y : (int)(anchor->y + anchor->h);
        popup->place.rect[2] = popup->place.rect[3] = 1;
    }
    popup_where(popup, anchor, &popup->place);
    /* A passive one (a tooltip) takes nothing: no grab, the keyboard stays
       where it is, and the pointer goes through it. */
    if (!popup->passive)
        surface_keyboard(surface, true);
    if (!desk_popup_open_at(&popup->window, &callia.globals, &surface->window, &popup->place,
                            popup->passive ? NULL : callia.seat, callia.input_serial, &popup_listener, popup)) {
        popup_free(popup);
        surface_keyboard(surface, false);
        return;
    }
    if (popup->passive && !popup->hover)
        surface_set_input(popup, INPUT_NONE);
    surface->popup = popup;
}

/* Out: plays its exit, or goes now without one. */
static void popup_leave(struct surface *popup)
{
    popup->leaving = true;
    if (anim_exiting(popup->anims) || anim_exit(popup->anims, now_seconds()))
        desk_window_redraw(&popup->window);
    else
        popup->closing = true; /* Closed from the loop. */
    surface_keyboard(popup->parent, false);
}

static void pointer_surface_gone(struct surface *surface);

/* The compositor dismissed it (a click on another client): it's unmapped
   already, so its exit can't play on it. It comes back passive in the same
   place (no grab, no input), its tree and animations as they were, and plays
   its exit there; then it goes as any leaving popup does. False when it has
   no exit to play, or can't be reopened. */
static bool popup_stand_in(struct surface *popup)
{
    if (popup->stand_in || !popup->parent || !popup->parent->window.configured)
        return false;
    double now = now_seconds();
    if (!anim_exiting(popup->anims) && !anim_exit(popup->anims, now))
        return false;
    pointer_surface_gone(popup);
    render_target_close(popup->target);
    popup->target = NULL;
    desk_window_close(&popup->window);
    memset(&popup->window, 0, sizeof popup->window);
    if (!desk_popup_open_at(&popup->window, &callia.globals, &popup->parent->window, &popup->place, NULL, 0,
                            &popup_listener, popup))
        return false;
    popup->stand_in = popup->passive = popup->leaving = true;
    popup->closed = false;
    surface_set_input(popup, INPUT_NONE);
    surface_keyboard(popup->parent, false);
    desk_window_redraw(&popup->window);
    return true;
}

/* After the parent's build: its Popup shown, changed or gone. */
static void popup_sync(struct surface *surface, const Node *node, const Node *anchor)
{
    struct surface *popup = surface->popup;
    if (popup && (popup->closed || popup->closing || popup->stand_in))
        return; /* Going: the loop closes it, and a later build opens it again. */
    if (!node) {
        if (popup && !popup->leaving)
            popup_leave(popup);
        return;
    }
    if (popup && popup->popup_key != node->key) {
        surface_destroy(popup); /* Another one: in its place, now. */
        popup = NULL;
    }
    if (!popup) {
        if (surface->window.configured)
            popup_open(surface, node, anchor);
        return;
    }
    Tree tree;
    if (!tree_init(&tree))
        return;
    if (!(tree.root = tree_copy(&tree, node))) {
        tree_free(&tree);
        return;
    }
    widgets_built(popup->widgets, &tree, &popup->tree);
    Tree old = popup->tree;
    popup->tree = tree;
    tree_free(&old);
    if (popup->leaving) { /* Back while leaving: from wherever it got to. */
        anim_cancel_exit(popup->anims);
        popup->leaving = false;
        surface_keyboard(surface, false);
    }
    anim_reconcile(popup->anims, popup->tree.root, now_seconds());
    DeskPopupPlace place = popup->place;
    popup_where(popup, anchor, &place);
    if (memcmp(&place, &popup->place, sizeof place) != 0) {
        popup->place = place;
        desk_popup_move(&popup->window, &callia.globals, &place);
    }
    surface_layout(popup);
    desk_window_redraw(&popup->window);
}

/* The ring on the widget Tab went to, and on no other: a subtree copied
   from the last build may have brought one. */
static void clear_rings(Node *node)
{
    node->ring = false;
    for (int i = 0; i < node->child_count; ++i)
        clear_rings(node->children[i]);
}

static int path_to(Node *node, uint64_t key, Node **path, int depth, int max);

static void surface_ring(struct surface *surface)
{
    Node *root = surface->tree.root;
    if (!root)
        return;
    clear_rings(root);
    uint64_t focus = surface->focus_shown && surface->widgets ? widgets_focus(surface->widgets) : 0;
    Node *path[MAX_PATH];
    int count = focus ? path_to(root, focus, path, 0, MAX_PATH) : 0;
    if (count && path[count - 1]->kind != NODE_INPUT)
        path[count - 1]->ring = true;
}

/* Build the surface's own tree from the script, for its output and with
   the pointer's hover. A failure keeps the tree it has. A popup's build
   is its parent's. */
static bool surface_build(struct surface *surface)
{
    if (surface->parent)
        surface = surface->parent;
    struct component *component = surface->component;
    if (!component->script)
        return true;
    /* screen.width and .height: what callia's bars leave of the output. */
    int area[4] = {0};
    int whole[2] = {surface->output ? surface->output->logical_width : 0,
                    surface->output ? surface->output->logical_height : 0};
    if (surface->output && surface->output->logical_width > 0) {
        int zone[4] = {0};
        output_zones(surface->output, surface, zone);
        area[0] = zone[3], area[1] = zone[0];
        area[2] = surface->output->logical_width - zone[1] - zone[3];
        area[3] = surface->output->logical_height - zone[0] - zone[2];
    } else if (surface_fills(surface)) {
        /* On the compositor's choice of output and covering it: the size it
           was given is the output's (the picker's wall is laid out by it). */
        area[2] = whole[0] = surface->window.width;
        area[3] = whole[1] = surface->window.height;
    }
    surface->built_w = area[2], surface->built_h = area[3];
    BuildContext context = {
        .screen = surface->output ? surface->output->name : NULL,
        .screen_x = area[0], .screen_y = area[1],
        .output_width = whole[0],
        .output_height = whole[1],
        .screen_width = area[2], .screen_height = area[3],
        .slot = surface,
        .hovered = surface->hovered,
        .hovered_count = surface->hovered_count,
        .pressed = surface->pressed,
        .widgets = surface->widgets,
        .popup_widgets = surface->popup ? surface->popup->widgets : NULL,
        .covered = surface->covered,
    };
    /* What's hovered in its popup counts too: the popup's widgets are built
       here. So does the item Tab or an arrow key went to in a popup, which
       looks hovered, as a menu's does (elsewhere it gets a ring). */
    struct surface *popup = surface->popup;
    uint64_t popup_focus = popup && popup->focus_shown && popup->widgets ? widgets_focus(popup->widgets) : 0;
    uint64_t *both = NULL;
    if ((popup && popup->hovered_count) || popup_focus) {
        size_t extra = popup ? popup->hovered_count : 0;
        both = malloc(sizeof *both * (surface->hovered_count + extra + 1));
        if (both) {
            size_t n = 0;
            if (surface->hovered_count)
                memcpy(both, surface->hovered, sizeof *both * surface->hovered_count);
            n += surface->hovered_count;
            if (extra)
                memcpy(both + n, popup->hovered, sizeof *both * extra);
            n += extra;
            if (popup_focus)
                both[n++] = popup_focus;
            context.hovered = both;
            context.hovered_count = n;
        }
    }
    if (popup && popup->pressed)
        context.pressed = true;
    Tree tree;
    char error[2048];
    bool built = script_build(component->script, &tree, &context, error, sizeof error);
    free(both);
    if (!built) {
        set_error(component, error, false);
        component->surface_failed = true;
        return false;
    }
    Node *anchor = NULL;
    Node *lifted = tree.root ? popup_lift(tree.root, &anchor) : NULL;
    Tree old = surface->tree;
    if (surface->widgets)
        widgets_built(surface->widgets, &tree, &old);
    surface->tree = tree;
    tree_free(&old);
    if (surface->anims)
        anim_reconcile(surface->anims, surface->tree.root, now_seconds());
    char *wanted = script_take_focus(component->script);
    if (wanted && surface->widgets && widgets_focus_id(surface->widgets, &surface->tree, wanted))
        surface->focus_shown = true;
    free(wanted);
    char *show = surface->parent ? NULL : script_take_show(component->script);
    if (show) {
        free(surface->show_wanted);
        surface->show_wanted = show;
        surface->show_tries = 0;
    }
    surface_ring(surface);
    surface_layout(surface);
    popup_sync(surface, lifted, anchor);
    return true;
}

/* Popups outside except, told to close (on_close): a press outside one.
   True when there was one. */
static bool popups_dismiss(const struct surface *except, const char *why);

/* The pointer came onto or off widgets, or a button went down or up: their
   hovered and pressed looks. Plain values switch here, without Lua; a
   binding in one (build) runs the build again. */
static void surface_pointer_look(struct surface *surface, bool build)
{
    if (build) {
        if (surface_build(surface)) {
            desk_window_redraw(&surface->window);
            if (surface->parent)
                desk_window_redraw(&surface->parent->window);
        }
        return;
    }
    AnimStore *anims = surface_anims(surface);
    if (anims && anim_restyle(anims, surface_tree(surface)->root, surface->hovered, surface->hovered_count,
                              surface->pressed, now_seconds())) {
        surface_layout(surface); /* A size may have changed: pointer events test against it. */
        desk_window_redraw(&surface->window);
    }
}

/* The widgets with handlers, outermost first: the input region of a
   Layer with input = "shape". Widgets leaving aren't in it. */
static void shape_add(const Node *node, struct wl_region *region, uint64_t *hash)
{
    if (node->ghost)
        return;
    if (node->events) {
        int box[4] = {(int)floorf(node->x), (int)floorf(node->y), (int)ceilf(node->x + node->w),
                      (int)ceilf(node->y + node->h)};
        if (region)
            wl_region_add(region, box[0], box[1], box[2] - box[0], box[3] - box[1]);
        for (int i = 0; i < 4; ++i)
            *hash = (*hash ^ (uint64_t)(uint32_t)box[i]) * 1099511628211u;
        return;
    }
    for (int i = 0; i < node->child_count; ++i)
        shape_add(node->children[i], region, hash);
}

static void surface_set_input(struct surface *surface, int input)
{
    if (input == INPUT_SHAPE) {
        const Node *root = surface_tree(surface)->root;
        uint64_t hash = 14695981039346656037u;
        if (root)
            shape_add(root, NULL, &hash);
        if (surface->input == input && surface->input_shape == hash)
            return;
        struct wl_region *region = wl_compositor_create_region(callia.globals.compositor);
        if (root)
            shape_add(root, region, &hash);
        wl_surface_set_input_region(surface->window.surface, region);
        wl_region_destroy(region);
        surface->input = input;
        surface->input_shape = hash;
        return;
    }
    if (surface->input == input && surface->window.surface)
        return;
    surface->input = input;
    if (input == INPUT_ALL) {
        wl_surface_set_input_region(surface->window.surface, NULL);
    } else {
        struct wl_region *region = wl_compositor_create_region(callia.globals.compositor);
        wl_surface_set_input_region(surface->window.surface, region);
        wl_region_destroy(region);
    }
}

/* livia says a window came over the surface, or went: its component
   builds again, reading screen.covered. */
static void surface_covered(void *data, bool covered)
{
    struct surface *surface = data;
    if (surface->covered == (int)covered)
        return;
    surface->covered = covered;
    if (surface->component->script)
        script_touch(surface->component->script, WATCH_SCREEN);
}

/* Follow whether windows cover it while its Layer asks to. */
static void surface_cover(struct surface *surface, bool want)
{
    if (want && !surface->cover && surface->window.surface && surface->window.layer)
        surface->cover = compositor_cover(surface->window.surface, surface_covered, surface);
    else if (!want && surface->cover) {
        compositor_cover_free(surface->cover);
        surface->cover = NULL;
        surface->covered = -1;
    }
}

/* Ask for the size its tree wants, and redraw. */
static void surface_update_size(struct surface *surface)
{
    Tree *tree = surface_tree(surface);
    if (!tree->root)
        return;
    if (tree->layer.window) {
        if (!surface->window.title || strcmp(surface->window.title, tree->layer.title) != 0)
            desk_window_set_title(&surface->window, tree->layer.title);
        if (tree->layer.min_size[0] != surface->width || tree->layer.min_size[1] != surface->height) {
            surface->width = tree->layer.min_size[0], surface->height = tree->layer.min_size[1];
            xdg_toplevel_set_min_size(surface->window.toplevel, surface->width, surface->height);
        }
        surface_layout(surface);
        desk_window_redraw(&surface->window);
        return;
    }
    int width, height, exclusive;
    surface_request(tree, &width, &height, &exclusive);
    if (width != surface->width || height != surface->height) {
        desk_layer_set_size(&surface->window, width, height);
        surface->width = width, surface->height = height;
    }
    /* The margin as this surface's build gave it: the Layer's settings
       are first read for no output in particular, where a margin that
       depends on screen can't be known. */
    if (memcmp(tree->layer.margin, surface->margin, sizeof surface->margin) != 0) {
        memcpy(surface->margin, tree->layer.margin, sizeof surface->margin);
        zwlr_layer_surface_v1_set_margin(surface->window.layer, surface->margin[0], surface->margin[1],
                                         surface->margin[2], surface->margin[3]);
    }
    if (exclusive != surface->exclusive) {
        zwlr_layer_surface_v1_set_exclusive_zone(surface->window.layer, exclusive);
        surface->exclusive = exclusive;
        /* What the bars leave changed: screen.width and .height. */
        struct component *any;
        wl_list_for_each(any, &callia.components, link) {
            if (any->script)
                script_touch(any->script, WATCH_SCREEN);
        }
    }
    /* surface_request laid it out at its content's size: back to the
       surface's own before the input region is taken from it, or a shaped
       region would be the content's for any commit in between (the
       keyboard's), and the pointer would fall out of it. */
    surface_layout(surface);
    surface_set_input(surface, tree->layer.input);
    surface_keyboard(surface, false);
    surface_cover(surface, tree->layer.cover);
    desk_window_redraw(&surface->window);
}

/* CALLIA_TIMING=1: the time from main to the first frame shown, and the
   memory then, on stderr once. -1 when not asked for, or done. */
static double timing_from = -1;

static void timing_report(const char *name)
{
    double ms = (now_seconds() - timing_from) * 1000;
    timing_from = -1;
    long pss = -1, anon = -1;
    FILE *file = fopen("/proc/self/smaps_rollup", "r");
    char line[256];
    while (file && fgets(line, sizeof line, file)) {
        sscanf(line, "Pss: %ld", &pss);
        sscanf(line, "Pss_Anon: %ld", &anon);
    }
    if (file)
        fclose(file);
    fprintf(stderr, "callia: %s: first frame %.1f ms after start; memory %ld kB (%ld kB its own)\n", name, ms, pss,
            anon);
}

static void surface_draw(void *data, DeskWindow *window)
{
    struct surface *surface = data;
    struct component *component = surface->component;
    Node *root = surface_tree(surface)->root;
    if (!root)
        return;
    double scale = desk_window_scale(window);
    int width, height;
    desk_window_buffer_size(window, &width, &height);
    if (!surface->target) {
        char error[256];
        surface->target = render_target_open(window->surface, width, height, error, sizeof error);
        if (!surface->target) {
            fprintf(stderr, "callia: %s: %s\n", component->name, error);
            return;
        }
    }
    double now = now_seconds();
    AnimStore *anims = surface_anims(surface);
    bool moving = surface_layout(surface);
    if (!surface->parent && surface_tree(surface)->layer.input == INPUT_SHAPE)
        surface_set_input(surface, INPUT_SHAPE); /* Before the frame's commit. */
    /* The error panel counts down: the bar shrinks, then the panel fades. */
    if (component == &callia.errors && callia.errors_left) {
        double left = callia.errors_until - now;
        double fraction = left <= 0 ? 0 : left / ERRORS_SECONDS;
        callia.errors_left->w = (float)(callia.errors_track->w * fraction);
        root->opacity *= (float)(left >= ERRORS_FADE ? 1 : left <= 0 ? 0 : left / ERRORS_FADE);
        moving |= left > 0;
    }
    surface_place(surface);
    render_ring_color(role_color("primary"));
    render_draw(surface->target, width, height, scale, root, component->error != NULL, role_color("error"));
    desk_window_present(window);
    if (!render_swap(surface->target))
        fprintf(stderr, "callia: %s: can't show a frame\n", component->name);
    if (timing_from >= 0)
        timing_report(component->name);
    if (anims && anim_exit_done(anims))
        surface->closing = true; /* It has left: close it from the loop. */
    else if (moving)
        window->dirty = true; /* Draw again on the next frame callback. */
}

const char *callia_palette_path(void)
{
    return callia.palette_path;
}

void app_quit(void)
{
    callia.running = false;
}

static void surface_closed(void *data, DeskWindow *window)
{
    (void)window;
    struct surface *surface = data;
    surface->closed = true;
    if ((callia_app || callia_greeter) && surface_tree(surface)->layer.window)
        callia.running = false; /* An app ends with its window. */
}

/* A Window's size to start at: its size = { w, h }, or desk's default. */
static void surface_initial_size(void *data, DeskWindow *window, int *width, int *height)
{
    (void)window;
    struct surface *surface = data;
    const LayerConfig *layer = &surface_tree(surface)->layer;
    if (layer->size[0] > 0 && layer->size[1] > 0)
        *width = layer->size[0], *height = layer->size[1];
}

static const DeskWindowListener surface_listener = {
    .draw = surface_draw, .close = surface_closed, .initial_size = surface_initial_size};

/* The compositor closed the popup: a click on another client. */
static void popup_closed(void *data, DeskWindow *window)
{
    (void)window;
    struct surface *popup = data;
    if (popup->closed)
        return; /* wlroots can say so more than once. */
    popup->closed = true; /* Closed from the loop. */
    if (popup->component->script && !popup->leaving)
        script_click(popup->component->script, popup->parent, popup->popup_key, "on_close", "outside");
}

static const DeskWindowListener popup_listener = {.draw = surface_draw, .close = popup_closed};

static void pointer_surface_gone(struct surface *surface);

static void surface_destroy(struct surface *surface)
{
    if (surface->popup) /* A popup goes before its parent. */
        surface_destroy(surface->popup);
    if (surface->parent) {
        surface->parent->popup = NULL;
        surface_keyboard(surface->parent, false);
    } else
        script_forget(surface->component->script, surface);
    pointer_surface_gone(surface);
    compositor_cover_free(surface->cover);
    render_target_close(surface->target);
    desk_window_close(&surface->window);
    wl_list_remove(&surface->link);
    tree_free(&surface->tree);
    anim_free(surface->anims);
    widgets_free(surface->widgets);
    free(surface->hovered);
    free(surface->show_wanted);
    if (callia.keyboard.focus == surface)
        callia.keyboard.focus = NULL;
    free(surface);
}

static void surface_create(struct component *component, struct output *output)
{
    struct surface *surface = calloc(1, sizeof *surface);
    if (!surface)
        return;
    surface->component = component;
    surface->output = output;
    surface->covered = -1;
    surface->widgets = widgets_new();
    /* desk_window_open starts at 1 too, but the first layout (below) comes
       before it: at 0, text measured nothing and fonts failed to open. */
    surface->window.buffer_scale = 1;
    if (component->script) {
        /* New: everything in it plays its enter. */
        surface->anims = anim_new();
        if (!surface->anims || !surface->widgets || !surface_build(surface)) {
            anim_free(surface->anims);
            widgets_free(surface->widgets);
            tree_free(&surface->tree);
            free(surface);
            return;
        }
    }
    const Tree *tree = surface_tree(surface);
    if (tree->layer.window) {
        if (!desk_window_open(&surface->window, &callia.globals, tree->layer.app_id, &surface_listener, surface)) {
            tree_free(&surface->tree);
            anim_free(surface->anims);
            widgets_free(surface->widgets);
            free(surface);
            return;
        }
        desk_window_set_title(&surface->window, tree->layer.title);
        surface->width = tree->layer.min_size[0], surface->height = tree->layer.min_size[1];
        if (surface->width || surface->height)
            xdg_toplevel_set_min_size(surface->window.toplevel, surface->width, surface->height);
        surface->input = INPUT_ALL;
        wl_list_insert(component->surfaces.prev, &surface->link);
        return;
    }
    surface_request(tree, &surface->width, &surface->height, &surface->exclusive);
    memcpy(surface->margin, tree->layer.margin, sizeof surface->margin);
    DeskLayerConfig config = {
        .layer = tree->layer.layer,
        .anchor = tree->layer.anchor,
        .width = surface->width,
        .height = surface->height,
        .margin_top = tree->layer.margin[0],
        .margin_right = tree->layer.margin[1],
        .margin_bottom = tree->layer.margin[2],
        .margin_left = tree->layer.margin[3],
        .exclusive_zone = surface->exclusive,
        .keyboard = (uint32_t)tree->layer.keyboard,
    };
    surface->keyboard = config.keyboard;
    if (!desk_layer_open(&surface->window, &callia.globals, callia.layer_shell, output ? output->wl_output : NULL,
                         tree->layer.name_space, &config, &surface_listener, surface)) {
        tree_free(&surface->tree);
        anim_free(surface->anims);
        widgets_free(surface->widgets);
        free(surface);
        return;
    }
    surface->input = INPUT_ALL;
    surface_set_input(surface, tree->layer.input);
    surface_cover(surface, tree->layer.cover);
    wl_list_insert(component->surfaces.prev, &surface->link);
}

static void component_close_surfaces(struct component *component)
{
    struct surface *surface, *next;
    wl_list_for_each_safe(surface, next, &component->surfaces, link)
        surface_destroy(surface);
}

static void component_redraw(struct component *component)
{
    struct surface *surface;
    wl_list_for_each(surface, &component->surfaces, link) desk_window_redraw(&surface->window);
}

/* Give the component a surface on each output its Layer asks for. */
static void component_open_surfaces(struct component *component)
{
    if (!component->tree.root || !component->tree.layer.visible)
        return;
    bool had = !wl_list_empty(&component->surfaces);
    if (component->tree.layer.window) {
        if (!had)
            surface_create(component, NULL);
        return;
    }
    if (!callia.layer_shell)
        return;
    const char *want = component->tree.layer.output;
    if (strcmp(want, "focused") == 0) {
        if (!had)
            surface_create(component, NULL);
    } else {
        struct output *output;
        wl_list_for_each(output, &callia.outputs, link) {
            if (!output->ready || (strcmp(want, "all") != 0 && (!output->name || strcmp(want, output->name) != 0)))
                continue;
            bool has = false;
            struct surface *surface;
            wl_list_for_each(surface, &component->surfaces, link) has |= surface->output == output;
            if (!has)
                surface_create(component, output);
        }
    }
    /* The error panel's animation is the component's: it enters when the
       panel appears. */
    if (!had && !wl_list_empty(&component->surfaces) && component->anims) {
        anim_reset(component->anims);
        anim_reconcile(component->anims, component->tree.root, now_seconds());
    }
}

static bool same_string(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

/* A new tree is in: show or hide the component, and keep its surfaces when
   only the size or the content changed, else make them again. Surfaces
   kept are built again for their outputs. */
static void component_apply(struct component *component, Tree *old)
{
    const LayerConfig *a = &component->tree.layer;
    struct surface *surface, *next;
    if (!a->visible) {
        /* Leaving: each surface plays its exit, and its last frame closes it. */
        wl_list_for_each_safe(surface, next, &component->surfaces, link) {
            AnimStore *anims = surface_anims(surface);
            if (surface->keyboard != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
                /* Leaving: the keyboard goes back to the windows now, not after the exit. */
                surface->keyboard = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;
                zwlr_layer_surface_v1_set_keyboard_interactivity(surface->window.layer, surface->keyboard);
            }
            if (surface->anims)
                surface_build(surface);
            if (anims && (anim_exiting(anims) || anim_exit(anims, now_seconds())))
                desk_window_redraw(&surface->window);
            else
                surface_destroy(surface);
        }
        return;
    }
    const LayerConfig *b = old->root ? &old->layer : NULL;
    bool same = b && !wl_list_empty(&component->surfaces) && a->layer == b->layer && a->anchor == b->anchor &&
                memcmp(a->margin, b->margin, sizeof a->margin) == 0 && same_string(a->output, b->output) &&
                same_string(a->name_space, b->name_space);
    if (!same) {
        component_close_surfaces(component);
        component_open_surfaces(component);
        return;
    }
    wl_list_for_each(surface, &component->surfaces, link) {
        AnimStore *anims = surface_anims(surface);
        /* Shown again while leaving: back from wherever it got to. The exit
           is called off before the build reconciles, so the fresh tree's
           values are the targets: after a build, layout has written the
           exit's values into the nodes, and those would be. */
        bool back = anims && anim_exiting(anims);
        if (back) {
            anim_cancel_exit(anims);
            surface->closing = false;
        }
        if (surface->anims)
            surface_build(surface);
        else if (back)
            anim_reconcile(anims, surface_tree(surface)->root, now_seconds());
        if (back) {
            /* Nothing else asks for a frame; and the keyboard it gave up. */
            surface_keyboard(surface, false);
            desk_window_redraw(&surface->window);
        }
        surface_update_size(surface);
    }
}

/* Errors */

static void set_error(struct component *component, const char *message, bool runtime)
{
    if (!component->last_error || strcmp(component->last_error, message) != 0) {
        if (!runtime) /* script.c printed a callback's already. */
            fprintf(stderr, "callia: %s\n", message);
        free(component->last_error);
        component->last_error = strdup(message);
        callia.errors_new = true;
    }
    if (!component->error || strcmp(component->error, message) != 0) {
        free(component->error);
        component->error = strdup(message);
        callia.errors_changed = true;
        component_redraw(component); /* The outline. */
    }
    component->runtime_error = runtime;
}

static void clear_error(struct component *component)
{
    if (!component->error)
        return;
    free(component->error);
    component->error = NULL;
    free(component->last_error);
    component->last_error = NULL;
    callia.errors_changed = true;
    component_redraw(component);
}

static void errors_hide(void)
{
    Tree old = callia.errors.tree;
    callia.errors.tree = (Tree){0};
    callia.errors_track = callia.errors_left = NULL;
    callia.errors_until = 0;
    component_close_surfaces(&callia.errors);
    tree_free(&old);
}

/* A node the error panel builds, with a fixed size where one is given. */
static Node *panel_node(Tree *tree, enum node_kind kind, int children, float width, float height)
{
    Node *node = tree_node(tree, kind, children);
    if (node) {
        node->width = node->base_width = width;
        node->height = node->base_height = height;
    }
    return node;
}

/* Show the components that have errors, for ERRORS_SECONDS, sliding in from
   the right; something new failing shows it again. */
static void errors_update(void)
{
    struct component *errors = &callia.errors;
    callia.errors_changed = false;
    int count = 0;
    struct component *component;
    wl_list_for_each(component, &callia.components, link) count += component->error != NULL;
    if (count == 0 || (!callia.errors_new && callia.errors_until == 0)) {
        /* Nothing is wrong, or nothing new while the panel is gone. */
        callia.errors_new = false;
        errors_hide();
        return;
    }
    int lines = 0;
    wl_list_for_each(component, &callia.components, link) {
        if (!component->error)
            continue;
        lines += 2;
        for (const char *p = component->error; *p; ++p)
            lines += *p == '\n';
    }
    Tree tree;
    if (!tree_init(&tree))
        return;
    Node *root = panel_node(&tree, NODE_BOX, 1, -1, -1);
    Node *column = panel_node(&tree, NODE_COLUMN, lines + 2, -1, -1);
    Node *space = panel_node(&tree, NODE_SPACER, 0, -1, 4);
    Node *track = panel_node(&tree, NODE_BOX, 1, -1, 3), *left = panel_node(&tree, NODE_BOX, 0, 0, 3);
    NodeAnim *slide = tree_alloc(&tree, sizeof *slide);
    if (!root || !column || !space || !track || !left || !slide) {
        tree_free(&tree);
        return;
    }
    /* A column of lines: the file in the urgent color, then its message,
       and the countdown along the bottom. */
    root->type = "Layer";
    root->align = ALIGN_STRETCH;
    root->background = role_color("surface_container_high");
    root->border = 2;
    root->border_color = role_color("error");
    for (int i = 0; i < 4; ++i)
        root->radius[i] = 8;
    root->padding[0] = root->padding[2] = 8;
    root->padding[1] = root->padding[3] = 12;
    root->max_width = 1200;
    root->clip = true;
    root->key = 1;
    for (int prop = PROP_OPACITY; prop <= PROP_TRANSLATE_X; ++prop)
        slide->spec[prop] = (AnimSpec){.kind = ANIM_SPRING, .stiffness = 400, .damping = 34};
    slide->enter[PROP_OPACITY][0] = 0;
    slide->enter[PROP_TRANSLATE_X][0] = 60;
    slide->has_enter = 1u << PROP_OPACITY | 1u << PROP_TRANSLATE_X;
    root->anim = slide;
    column->gap = 2;
    column->align = ALIGN_START;
    tree_add(root, column);
    wl_list_for_each(component, &callia.components, link) {
        if (!component->error)
            continue;
        Node *title = tree_node(&tree, NODE_TEXT, 0);
        if (!title)
            break;
        char heading[PATH_MAX + 64];
        snprintf(heading, sizeof heading, "%s has an error%s", component->name,
                 component->tree.root ? ": showing the last version that worked" : "");
        title->text = tree_strdup(&tree, heading);
        title->font = "monospace:bold";
        title->size = 14;
        title->color = role_color("error");
        tree_add(column, title);
        const char *start = component->error;
        for (;;) {
            const char *end = strchr(start, '\n');
            size_t length = end ? (size_t)(end - start) : strlen(start);
            Node *line = tree_node(&tree, NODE_TEXT, 0);
            char *copy = strndup(start, length);
            if (!line || !copy) {
                free(copy);
                break;
            }
            line->text = tree_strdup(&tree, copy);
            free(copy);
            line->font = "monospace";
            line->size = 13;
            line->color = role_color("on_surface");
            tree_add(column, line);
            if (!end)
                break;
            start = end + 1;
        }
    }
    space->grow = 0;
    tree_add(column, space);
    track->self = ALIGN_STRETCH;
    track->align = ALIGN_START;
    track->background = role_color("outline_variant");
    track->background.a = 0.35f;
    left->background = role_color("error");
    for (int i = 0; i < 4; ++i)
        track->radius[i] = left->radius[i] = 1.5f;
    tree_add(track, left);
    tree_add(column, track);
    tree.root = root;
    /* Top right, below the bars (it keeps clear of their exclusive zones). */
    tree.layer = (LayerConfig){
        .layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        .anchor = ANCHOR_TOP | ANCHOR_RIGHT,
        .margin = {8, 8, 0, 0},
        .exclusive = 0,
        .output = "focused",
        .name_space = "callia-errors",
        .visible = true,
        .input = true,
    };
    Tree old = errors->tree;
    errors->tree = tree;
    callia.errors_track = track;
    callia.errors_left = left;
    if (callia.errors_new || callia.errors_until == 0)
        callia.errors_until = now_seconds() + ERRORS_SECONDS;
    callia.errors_new = false;
    if (!wl_list_empty(&errors->surfaces))
        anim_reconcile(errors->anims, root, now_seconds());
    component_apply(errors, &old);
    tree_free(&old);
}

/* Components */

static struct component *component_find(const char *name)
{
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        if (strcmp(component->name, name) == 0)
            return component;
    }
    return NULL;
}

/* Run its bindings again and show what they make. A binding that fails
   leaves the last tree up, outlined. */
static void component_build(struct component *component)
{
    /* First for no output in particular, for the Layer's settings; then
       each surface for its own (in component_apply). */
    Tree tree;
    char error[2048];
    BuildContext context = {.first = true, .layer_only = true, .covered = -1};
    if (!script_build(component->script, &tree, &context, error, sizeof error)) {
        set_error(component, error, false);
        return;
    }
    component->surface_failed = false;
    Tree old = component->tree;
    component->tree = tree;
    component_apply(component, &old);
    tree_free(&old);
    /* No surface's build failed either: the error, if any, is gone. */
    if (!component->runtime_error && !component->surface_failed)
        clear_error(component);
}

/* Run the file from the start. When it fails, the script and tree that
   worked last stay. */
static void component_load(struct component *component)
{
    char error[2048], reason[1024];
    size_t length = component->embedded_size;
    char *source = component->embedded ? strndup(component->embedded, length)
                                       : script_read(component->path, &length, reason, sizeof reason);
    if (!source && component->embedded)
        snprintf(reason, sizeof reason, "out of memory");
    Script *script = NULL;
    if (!source)
        snprintf(error, sizeof error, "%s: %s", component->name, reason);
    else
        script = script_open(component->name, source, length, &callia.theme, component->keep, error, sizeof error);
    free(source);
    if (!script) {
        set_error(component, error, false);
        return;
    }
    script_close(component->script);
    component->script = script;
    component->runtime_error = false;
    clear_error(component);
    component_build(component);
}

static bool is_component(const char *name)
{
    size_t length = strlen(name);
    return name[0] != '.' && length > 4 && strcmp(name + length - 4, ".lua") == 0;
}

static void component_add(const char *name)
{
    struct component *component = component_find(name);
    if (!component) {
        component = calloc(1, sizeof *component);
        if (!component)
            return;
        component->keep = keep_new();
        if (asprintf(&component->path, "%s/%s", callia.app_file ? callia.app_directory : callia.directory, name) < 0 ||
            !component->keep ||
            !(component->name = strdup(name))) {
            keep_free(component->keep);
            free(component->path);
            free(component);
            return;
        }
        wl_list_init(&component->surfaces);
        wl_list_insert(callia.components.prev, &component->link);
    }
    component_load(component);
}

static void component_remove(struct component *component)
{
    component_close_surfaces(component);
    script_close(component->script);
    tree_free(&component->tree);
    keep_free(component->keep);
    wl_list_remove(&component->link);
    if (component->error)
        callia.errors_changed = true;
    free(component->error);
    free(component->last_error);
    free(component->name);
    free(component->path);
    free(component);
}

static int name_compare(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The greeter's fallback: a plain field on a plain background, with no
   options and nothing to go wrong, for a theme that can't load or throws. */
static const char fallback_theme[] = {
#include "fallback-lua.h"
};
static char *greeter_theme_problem; /* Why the theme can't even be tried, or NULL. */
static bool greeter_fell_back;

/* The theme's main.lua failed (or there's no theme to run): the fallback
   takes its place, told why. The fallback failing too ends callia. */
static void greeter_fallback(struct component *component, const char *why)
{
    if (greeter_fell_back) {
        fprintf(stderr, "callia: the fallback theme failed: %s\n", why);
        callia.running = false;
        callia.status = 1;
        return;
    }
    fprintf(stderr, "callia: the login theme failed, so the fallback shows: %s\n", why);
    greeter_fell_back = true;
    greetd_theme_failed(why);
    component->embedded = fallback_theme;
    component->embedded_size = sizeof fallback_theme;
    KeepStore *keep = keep_new();
    if (keep) { /* The theme's callia.keep values aren't the fallback's. */
        keep_free(component->keep);
        component->keep = keep;
    }
    component_load(component);
}

static void greeter_check(void)
{
    struct component *component = component_find("main.lua");
    /* A test shows the mistake in callia's error panel, to fix and save. */
    if (component && component->error && callia.running && callia_greeter_mode != GREETER_TEST)
        greeter_fallback(component, component->error);
}

/* Load every component in the directory, in name order; an app loads
   only its own file, the greeter only its theme's main.lua. */
static void components_scan(void)
{
    if (callia_greeter) {
        if (greeter_theme_problem) { /* No theme to try: the fallback at once, by the same name. */
            struct component *component = calloc(1, sizeof *component);
            if (!component || !(component->keep = keep_new()) || !(component->name = strdup("main.lua")) ||
                !(component->path = strdup("main.lua"))) {
                callia.running = false, callia.status = 1;
                return;
            }
            wl_list_init(&component->surfaces);
            wl_list_insert(callia.components.prev, &component->link);
            greeter_fallback(component, greeter_theme_problem);
        } else {
            component_add("main.lua");
        }
        greeter_check();
        return;
    }
    if (callia.app_file) {
        component_add(callia.app_file);
        return;
    }
    DIR *dir = opendir(callia.directory);
    if (!dir) {
        fprintf(stderr, "callia: %s: %s\n", callia.directory, strerror(errno));
        return;
    }
    char **names = NULL;
    size_t count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (!is_component(entry->d_name))
            continue;
        char **grown = realloc(names, (count + 1) * sizeof *names);
        if (!grown)
            break;
        names = grown;
        if ((names[count] = strdup(entry->d_name)))
            count++;
    }
    closedir(dir);
    qsort(names, count, sizeof *names, name_compare);
    for (size_t i = 0; i < count; ++i) {
        component_add(names[i]);
        free(names[i]);
    }
    free(names);
}

static void directory_changed(void)
{
    char buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    for (;;) {
        ssize_t length = read(callia.inotify, buffer, sizeof buffer);
        if (length <= 0)
            break;
        for (char *p = buffer; p < buffer + length;) {
            struct inotify_event *event = (struct inotify_event *)p;
            p += sizeof *event + event->len;
            if (event->mask & IN_IGNORED) {
                fprintf(stderr, "callia: %s went away; restart callia once it's back\n", callia.directory);
                continue;
            }
            if (!event->len)
                continue;
            if (event->wd == callia.lib_watch) {
                /* A shared module: whatever required it runs again. */
                if (!is_component(event->name))
                    continue;
                fprintf(stderr, "callia: lib/%s changed: reloading everything\n", event->name);
                struct component *component, *following;
                wl_list_for_each_safe(component, following, &callia.components, link) component_load(component);
                continue;
            }
            if (callia_greeter) { /* login-theme test: any of the theme's Lua runs main.lua again. */
                struct component *main_lua = component_find("main.lua");
                if (is_component(event->name) && main_lua && !(event->mask & (IN_DELETE | IN_MOVED_FROM))) {
                    fprintf(stderr, "callia: %s changed: running the theme again\n", event->name);
                    component_load(main_lua);
                }
                continue;
            }
            bool in_apps = callia.app_file && event->wd == callia.app_watch;
            if (callia.app_file && (in_apps ? strcmp(event->name, callia.app_file) != 0
                                           : strcmp(event->name, "callia.conf") != 0))
                continue; /* An app follows only its own file and callia.conf. */
            if (!in_apps && strcmp(event->name, "callia.conf") == 0) {
                fprintf(stderr, "callia: reloading callia.conf\n");
                config_load();
                continue;
            }
            if (!is_component(event->name))
                continue;
            if (event->mask & (IN_DELETE | IN_MOVED_FROM)) {
                struct component *component = component_find(event->name);
                if (component) {
                    fprintf(stderr, "callia: %s removed\n", event->name);
                    component_remove(component);
                }
            } else {
                fprintf(stderr, "callia: reloading %s\n", event->name);
                component_add(event->name);
            }
        }
    }
}

/* The palette changed: bindings that read the theme build again; a file
   that read it outside a binding runs again from the start. */
static void palette_changed(void)
{
    theme_load();
    share_look();
    struct component *component, *next;
    wl_list_for_each_safe(component, next, &callia.components, link) {
        if (!component->script)
            continue;
        if (script_watches(component->script) & WATCH_THEME_TOP)
            component_load(component);
        else
            script_touch(component->script, WATCH_THEME);
    }
    if (callia.errors.tree.root)
        callia.errors_changed = true;
}

/* The wall clock: bindings that show the second or the minute build again
   when it turns. */
static void clock_tick(void)
{
    time_t now = time(NULL);
    long minute = (long)(now / 60);
    unsigned what = (now != callia.second ? WATCH_SECOND : 0) | (minute != callia.minute ? WATCH_MINUTE : 0);
    callia.second = now;
    callia.minute = minute;
    /* A new time zone (Settings › Date and time, timedatectl): glibc reads
       /etc/localtime again on tzset when it changed; localtime_r alone doesn't. */
    if (what & WATCH_MINUTE)
        tzset();
    if ((what & WATCH_MINUTE) && callia.look.mode == MODE_AUTO && callia.theme.count && mode_dark() != callia.theme.dark)
        palette_changed(); /* auto's time to turn light or dark. */
    if (!what)
        return;
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        if (component->script)
            script_touch(component->script, what);
    }
}

/* Milliseconds until the clock next turns for some binding, or -1. */
static int clock_timeout(void)
{
    unsigned watches = 0;
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        if (component->script)
            watches |= script_watches(component->script);
    }
    if (!(watches & (WATCH_SECOND | WATCH_MINUTE)))
        return -1;
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    long into = (long)(now.tv_nsec / 1000000);
    if (watches & WATCH_SECOND)
        return (int)(1000 - into) + 1;
    return (int)((59 - now.tv_sec % 60) * 1000 + (1000 - into)) + 1;
}

/* Services */

void services_changed(unsigned what)
{
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        if (component->script)
            script_touch(component->script, what);
    }
}

void services_lua(struct lua_State *L)
{
    compositor_lua(L);
    audio_lua(L);
    battery_lua(L);
    apps_lua(L);
    status_lua(L);
    notifications_lua(L);
    media_lua(L);
    polkit_lua(L);
    wallpaper_lua(L);
    calendar_lua(L);
}

const char *output_name(struct wl_output *wl_output)
{
    struct output *output;
    wl_list_for_each(output, &callia.outputs, link) {
        if (output->wl_output == wl_output)
            return output->name;
    }
    return NULL;
}

/* The pointer */

static void pointer_surface_gone(struct surface *surface)
{
    if (callia.pointer.focus == surface)
        callia.pointer.focus = NULL;
    if (callia.pointer.target_surface == surface) {
        callia.pointer.target_surface = NULL;
        callia.pointer.has_target = false;
    }
}

/* The widgets under the pointer on its surface, root first. */
static int pointer_path(struct surface *surface, Node **path)
{
    Node *root = surface_tree(surface)->root;
    return root ? tree_hit(root, callia.pointer.x, callia.pointer.y, path, MAX_PATH) : 0;
}

/* The deepest widget in path with any of events, or NULL. */
static Node *path_target(Node **path, int count, unsigned events)
{
    for (int i = count - 1; i >= 0; --i) {
        if (path[i]->events & events)
            return path[i];
    }
    return NULL;
}

/* The link under the pointer, when the widget under it is a Text with
   on_link. */
static const char *link_under(struct surface *surface, Node **path, int count)
{
    if (count == 0)
        return NULL;
    const Node *node = path[count - 1];
    if (node->kind != NODE_TEXT || !(node->events & EVENT_LINK))
        return NULL;
    const RichLayout *rich = node_rich(node, desk_window_scale(&surface->window));
    return rich ? rich_link_at(rich, (float)callia.pointer.x - node->x - node->padding[3],
                               (float)callia.pointer.y - node->y - node->padding[0])
                : NULL;
}

static void pointer_set_cursor(int shape)
{
    if (!callia.pointer.cursor || shape == callia.pointer.shape)
        return;
    static const uint32_t shapes[] = {
        [CURSOR_DEFAULT] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT,
        [CURSOR_POINTER] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER,
        [CURSOR_TEXT] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT,
        [CURSOR_GRAB] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB,
        [CURSOR_NOT_ALLOWED] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED,
        [CURSOR_COL_RESIZE] = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE,
    };
    wp_cursor_shape_device_v1_set_shape(callia.pointer.cursor, callia.pointer.serial, shapes[shape]);
    callia.pointer.shape = shape;
}

static bool has_key(const uint64_t *keys, size_t count, uint64_t key)
{
    for (size_t i = 0; i < count; ++i) {
        if (keys[i] == key)
            return true;
    }
    return false;
}

/* Find what's under the pointer now: tell widgets it came or went, build
   the surface again when a hovered look changes, and set the cursor. */
static void pointer_update(void)
{
    struct surface *surface = callia.pointer.focus;
    if (!surface)
        return;
    Node *path[MAX_PATH];
    int count = pointer_path(surface, path);
    int shape = CURSOR_DEFAULT;
    for (int i = count - 1; i >= 0; --i) {
        if (path[i]->cursor != CURSOR_INHERIT) {
            shape = path[i]->cursor;
            break;
        }
    }
    if (surface->component == &callia.errors || link_under(surface, path, count))
        shape = CURSOR_POINTER; /* A click dismisses it, or opens the link. */
    pointer_set_cursor(shape);

    uint64_t keys[MAX_PATH];
    bool styled = false;
    for (int i = 0; i < count; ++i) {
        keys[i] = path[i]->key;
        styled |= path[i]->styled;
    }
    /* on_motion: where the pointer is on each widget under it that asks. */
    if (surface->component->script && surface->tree.root) {
        uint64_t moving[MAX_PATH];
        int moving_count = 0;
        for (int i = 0; i < count; ++i) {
            if (path[i]->events & EVENT_MOTION)
                moving[moving_count++] = keys[i];
        }
        for (int i = 0; i < moving_count && surface->tree.root; ++i) {
            float x = callia.pointer.x, y = callia.pointer.y;
            Node *node = tree_local(surface->tree.root, moving[i], &x, &y);
            if (node)
                script_motion(surface->component->script, slot_of(surface), moving[i], x - node->x, y - node->y);
        }
    }
    bool changed = (size_t)count != surface->hovered_count;
    for (int i = 0; !changed && i < count; ++i)
        changed = keys[i] != surface->hovered[i];
    if (!changed)
        return;
    if (surface->focus_shown) { /* The pointer took over from the keyboard. */
        surface->focus_shown = false;
        styled = true;
    }
    uint64_t *old = surface->hovered;
    size_t old_count = surface->hovered_count;
    bool old_styled = surface->hover_styled;
    surface->hovered = count ? malloc(sizeof *keys * (size_t)count) : NULL;
    surface->hovered_count = surface->hovered ? (size_t)count : 0;
    if (surface->hovered)
        memcpy(surface->hovered, keys, sizeof *keys * (size_t)count);
    surface->hover_styled = styled;
    Script *script = surface->component->script;
    if (script) {
        for (size_t i = 0; i < old_count; ++i) {
            if (!has_key(keys, (size_t)count, old[i]))
                script_hover(script, slot_of(surface), old[i], false);
        }
        for (int i = 0; i < count; ++i) {
            if ((path[i]->events & EVENT_HOVER) && !has_key(old, old_count, keys[i]))
                script_hover(script, slot_of(surface), keys[i], true);
        }
    }
    free(old);
    surface_pointer_look(surface, styled || old_styled);
}

static struct surface *surface_of(struct wl_surface *wl_surface)
{
    if (!wl_surface)
        return NULL;
    struct component *component;
    struct surface *surface;
    wl_list_for_each(surface, &callia.errors.surfaces, link) {
        if (surface->window.surface == wl_surface)
            return surface;
    }
    wl_list_for_each(component, &callia.components, link) {
        wl_list_for_each(surface, &component->surfaces, link) {
            if (surface->window.surface == wl_surface)
                return surface;
            if (surface->popup && surface->popup->window.surface == wl_surface)
                return surface->popup;
        }
    }
    return NULL;
}

static bool popups_dismiss(const struct surface *except, const char *why)
{
    /* Their keys first: on_close builds again, which may close them. */
    struct open_popup {
        Script *script;
        const struct surface *slot;
        uint64_t key;
    } open[64];
    int count = 0;
    struct component *component;
    struct surface *surface;
    wl_list_for_each(component, &callia.components, link) {
        wl_list_for_each(surface, &component->surfaces, link) {
            struct surface *popup = surface->popup;
            if (popup && popup != except && !popup->passive && !popup->leaving && !popup->closing && !popup->closed &&
                component->script && count < 64)
                open[count++] = (struct open_popup){component->script, surface, popup->popup_key};
        }
    }
    for (int i = 0; i < count; ++i)
        script_click(open[i].script, open[i].slot, open[i].key, "on_close", why);
    return count > 0;
}

/* Leaving a surface: nothing on it is hovered any more. */
static void pointer_leave_surface(void)
{
    struct surface *surface = callia.pointer.focus;
    callia.pointer.focus = NULL;
    callia.pointer.held = false;
    if (!surface)
        return;
    Script *script = surface->component->script;
    for (size_t i = 0; script && i < surface->hovered_count; ++i)
        script_hover(script, slot_of(surface), surface->hovered[i], false);
    free(surface->hovered);
    surface->hovered = NULL;
    surface->hovered_count = 0;
    bool build = surface->hover_styled;
    surface->hover_styled = false;
    surface->pressed = false;
    surface_pointer_look(surface, build);
}

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *wl_surface,
                          wl_fixed_t x, wl_fixed_t y)
{
    (void)data, (void)pointer;
    pointer_leave_surface();
    callia.pointer.serial = serial;
    callia.pointer.shape = -1;
    callia.pointer.focus = surface_of(wl_surface);
    callia.pointer.x = (float)wl_fixed_to_double(x);
    callia.pointer.y = (float)wl_fixed_to_double(y);
    pointer_update();
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *wl_surface)
{
    (void)data, (void)pointer, (void)serial, (void)wl_surface;
    pointer_leave_surface();
}

/* A drag: the pointer as fractions of the widget it went down on, in that
   widget's own frame. */
static void pointer_drag(const char *phase)
{
    struct surface *surface = callia.pointer.target_surface;
    if (!surface || !surface->component->script || !surface->tree.root)
        return;
    float x = callia.pointer.x, y = callia.pointer.y;
    Node *node = tree_local(surface->tree.root, callia.pointer.target, &x, &y);
    if (!node || node->w <= 0 || node->h <= 0)
        return;
    double fx = (x - node->x) / node->w, fy = (y - node->y) / node->h;
    fx = fx < 0 ? 0 : fx > 1 ? 1 : fx;
    fy = fy < 0 ? 0 : fy > 1 ? 1 : fy;
    script_drag(surface->component->script, slot_of(surface), callia.pointer.target, fx, fy, phase,
                callia.pointer.x, callia.pointer.y);
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)data, (void)pointer, (void)time;
    callia.pointer.x = (float)wl_fixed_to_double(x);
    callia.pointer.y = (float)wl_fixed_to_double(y);
    if (callia.pointer.held && callia.pointer.dragging && callia.pointer.target_surface == callia.pointer.focus)
        pointer_drag("move");
    pointer_update();
}

static const char *button_name(uint32_t button)
{
    switch (button) {
    case BTN_LEFT: return "left";
    case BTN_RIGHT: return "right";
    case BTN_MIDDLE: return "middle";
    case BTN_SIDE: return "back";
    case BTN_EXTRA: return "forward";
    default: return "other";
    }
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t state)
{
    (void)data, (void)pointer, (void)time;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED)
        callia.input_serial = serial;
    struct surface *surface = callia.pointer.focus;
    if (state == WL_POINTER_BUTTON_STATE_RELEASED && callia.pointer.swallow) {
        callia.pointer.swallow = false;
        callia.pointer.held = false;
        return;
    }
    /* A press outside a popup closes it, and does nothing else: a second
       press on what opened it doesn't open it again. */
    if (state == WL_POINTER_BUTTON_STATE_PRESSED && popups_dismiss(surface, "outside")) {
        callia.pointer.swallow = true;
        return;
    }
    if (!surface)
        return;
    if (surface->component == &callia.errors) {
        if (state == WL_POINTER_BUTTON_STATE_RELEASED)
            callia.errors_until = now_seconds(); /* Gone on the next turn of the loop. */
        return;
    }
    Script *script = surface->component->script;
    Node *path[MAX_PATH];
    int count = pointer_path(surface, path);
    const char *link = link_under(surface, path, count);
    Node *target = link ? path[count - 1] : path_target(path, count, EVENT_CLICK | EVENT_PRESS | EVENT_DRAG);
    const char *name = button_name(button);
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        /* A press on an Input gives it the keyboard and puts the cursor there. */
        if (count > 0 && path[count - 1]->kind == NODE_INPUT && surface->widgets) {
            widgets_click(surface->widgets, &surface->tree, path[count - 1], callia.pointer.x,
                          desk_window_scale(&surface->window));
            desk_window_redraw(&surface->window);
        }
        callia.pointer.held = true;
        callia.pointer.has_target = target != NULL;
        callia.pointer.target = target ? target->key : 0;
        callia.pointer.target_surface = surface;
        callia.pointer.dragging = target && (target->events & EVENT_DRAG) && button == BTN_LEFT;
        if (script && target && (target->events & EVENT_PRESS))
            script_click(script, slot_of(surface), target->key, "on_press", name);
        if (callia.pointer.dragging)
            pointer_drag("start");
        if (!surface->pressed) {
            surface->pressed = true;
            surface_pointer_look(surface, surface->hover_styled);
        }
        return;
    }
    callia.pointer.held = false;
    bool had = callia.pointer.has_target && callia.pointer.target_surface == surface;
    if (had && callia.pointer.dragging)
        pointer_drag("end");
    callia.pointer.dragging = false;
    uint64_t down = callia.pointer.target;
    callia.pointer.has_target = false;
    if (script && had) {
        script_click(script, slot_of(surface), down, "on_release", name);
        /* A click is a press and a release on the same widget. */
        if (link && target->key == down && button == BTN_LEFT)
            script_text(script, slot_of(surface), down, "on_link", link);
        else if (target && target->key == down && (target->events & EVENT_CLICK))
            script_click(script, slot_of(surface), down, "on_click", name);
    }
    if (surface->pressed) {
        surface->pressed = false;
        surface_pointer_look(surface, surface->hover_styled);
    }
}

/* Scrolling comes in pieces until a frame: wheel steps (value120, or
   discrete before version 8) or touchpad distance. */
static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis, wl_fixed_t value)
{
    (void)data, (void)pointer, (void)time;
    if (axis > 1)
        return;
    callia.pointer.distance[axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL] += wl_fixed_to_double(value);
    callia.pointer.pixels[axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL] += wl_fixed_to_double(value);
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t discrete)
{
    (void)data, (void)pointer;
    if (axis > 1 || wl_pointer_get_version(callia.pointer.pointer) >= WL_POINTER_AXIS_VALUE120_SINCE_VERSION)
        return;
    callia.pointer.steps[axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL] += discrete;
    callia.pointer.discrete = true;
}

static void pointer_axis_value120(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t value120)
{
    (void)data, (void)pointer;
    if (axis > 1)
        return;
    int i = axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL;
    callia.pointer.value120[i] += value120;
    callia.pointer.steps[i] += callia.pointer.value120[i] / 120;
    callia.pointer.value120[i] %= 120;
    callia.pointer.discrete = true;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis)
{
    (void)data, (void)pointer, (void)time;
    if (axis <= 1)
        callia.pointer.distance[axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL] = 0;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
        callia.pointer.stopped = true;
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
    (void)data, (void)pointer;
    int steps[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
        if (callia.pointer.discrete) {
            steps[i] = callia.pointer.steps[i];
            callia.pointer.distance[i] = 0; /* The wheel's distance came with its steps. */
        } else {
            steps[i] = (int)(callia.pointer.distance[i] / SCROLL_STEP);
            callia.pointer.distance[i] -= steps[i] * SCROLL_STEP;
        }
        callia.pointer.steps[i] = 0;
    }
    bool discrete = callia.pointer.discrete, stopped = callia.pointer.stopped;
    double pixels = callia.pointer.pixels[0];
    callia.pointer.discrete = callia.pointer.stopped = false;
    callia.pointer.pixels[0] = callia.pointer.pixels[1] = 0;
    struct surface *surface = callia.pointer.focus;
    /* Scrolling outside an open popup closes it, and scrolls nothing: the
       popup is placed by its button, which a Scroll would carry away. */
    if ((steps[0] || steps[1] || pixels != 0) && popups_dismiss(surface, "scroll"))
        return;
    if (!surface || !surface->component->script)
        return;
    Node *path[MAX_PATH];
    int count = pointer_path(surface, path);
    /* The deepest widget that scrolls: a Scroll moves itself by pixels,
       anything else with on_scroll gets steps. */
    for (int i = count - 1; i >= 0; --i) {
        Node *node = path[i];
        if (node->kind == NODE_SCROLL && surface->widgets && node->content_h > node->h + 0.5f) {
            double now = now_seconds();
            if (steps[0] || pixels != 0)
                widgets_scroll(surface->widgets, node, (float)(discrete ? steps[0] * 60.0 : pixels), now);
            if (stopped && !discrete)
                widgets_scroll_stop(surface->widgets, node, now);
            desk_window_redraw(&surface->window);
            return;
        }
        if (node->events & EVENT_SCROLL) {
            if (steps[0] || steps[1])
                script_scroll(surface->component->script, slot_of(surface), node->key, steps[0], steps[1]);
            return;
        }
    }
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source)
{
    (void)data, (void)pointer, (void)source;
}

static void pointer_axis_relative_direction(void *data, struct wl_pointer *pointer, uint32_t axis,
                                            uint32_t direction)
{
    (void)data, (void)pointer, (void)axis, (void)direction;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
    .frame = pointer_frame,
    .axis_source = pointer_axis_source,
    .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete,
    .axis_value120 = pointer_axis_value120,
    .axis_relative_direction = pointer_axis_relative_direction,
};

static void pointer_release(void)
{
    pointer_leave_surface();
    if (callia.pointer.cursor)
        wp_cursor_shape_device_v1_destroy(callia.pointer.cursor);
    if (callia.pointer.pointer) {
        if (wl_pointer_get_version(callia.pointer.pointer) >= WL_POINTER_RELEASE_SINCE_VERSION)
            wl_pointer_release(callia.pointer.pointer);
        else
            wl_pointer_destroy(callia.pointer.pointer);
    }
    callia.pointer.cursor = NULL;
    callia.pointer.pointer = NULL;
}

/* The keyboard */

/* The nodes from root down to the one keyed key; how many, 0 if absent. */
static int path_to(Node *node, uint64_t key, Node **path, int depth, int max)
{
    if (depth >= max || node->ghost)
        return 0;
    path[depth] = node;
    if (node->key == key)
        return depth + 1;
    for (int i = 0; i < node->child_count; ++i) {
        int found = path_to(node->children[i], key, path, depth + 1, max);
        if (found)
            return found;
    }
    return 0;
}

/* A keysym's name as components see it: xkb's, with a few made plainer. */
static void key_name(xkb_keysym_t sym, char *name, size_t size)
{
    static const struct {
        xkb_keysym_t sym;
        const char *name;
    } plain[] = {
        {XKB_KEY_Next, "Page_Down"}, {XKB_KEY_Prior, "Page_Up"}, {XKB_KEY_ISO_Left_Tab, "Tab"},
        {XKB_KEY_KP_Enter, "Return"},
    };
    for (size_t i = 0; i < sizeof plain / sizeof *plain; ++i) {
        if (plain[i].sym == sym) {
            snprintf(name, size, "%s", plain[i].name);
            return;
        }
    }
    if (xkb_keysym_get_name(sym, name, size) < 0)
        snprintf(name, size, "unknown");
}

/* A key went down (or repeated): to the focused Input to edit, then to
   on_key from the Input (or the Layer, with none) up, until one takes it. */
/* A key no handler took. Tab moves the focus (Shift+Tab back), and Down
   and Up do in a popup; Return and Space click the widget it's on; Escape
   closes a popup. */
static void keyboard_default(struct surface *surface, const char *name, unsigned mods)
{
    Script *script = surface->component->script;
    bool popup = surface->parent != NULL;
    if (popup && strcmp(name, "Escape") == 0 && !surface->leaving) {
        script_click(script, surface->parent, surface->popup_key, "on_close", "escape");
        return;
    }
    if (!surface->widgets || (mods & (DESK_MOD_CTRL | DESK_MOD_ALT | DESK_MOD_LOGO)))
        return;
    int by = 0;
    if (strcmp(name, "Tab") == 0)
        by = mods & DESK_MOD_SHIFT ? -1 : 1;
    else if (popup && strcmp(name, "Down") == 0)
        by = 1;
    else if (popup && strcmp(name, "Up") == 0)
        by = -1;
    if (by) {
        uint64_t focus = widgets_focus_move(surface->widgets, &surface->tree, by);
        if (focus) {
            surface->focus_shown = true;
            surface_pointer_look(surface, true);
            if (surface->widgets && widgets_show(surface->widgets, &surface->tree, focus))
                desk_window_redraw(&surface->window);
        }
        return;
    }
    uint64_t focus = widgets_focus(surface->widgets);
    if (!focus || (strcmp(name, "Return") != 0 && strcmp(name, "space") != 0))
        return;
    Node *path[MAX_PATH];
    int count = surface->tree.root ? path_to(surface->tree.root, focus, path, 0, MAX_PATH) : 0;
    Node *node = count ? path[count - 1] : NULL;
    if (node && node->kind != NODE_INPUT && (node->events & EVENT_CLICK))
        script_click(script, slot_of(surface), focus, "on_click", "left");
}

static void keyboard_key_down(uint32_t key)
{
    struct surface *surface = callia.keyboard.focus;
    /* Keys go to its popup while one is open: the surface took the keyboard
       for it. Not to a passive one (a tooltip, a hover card, suggestions
       under a field): it took nothing, and the keys stay where they were. */
    if (surface && surface->popup && !surface->popup->passive && !surface->popup->leaving &&
        !surface->popup->closing && !surface->popup->closed)
        surface = surface->popup;
    if (!surface || !surface->component->script || !surface->tree.root)
        return;
    Script *script = surface->component->script;
    DeskKeyboard *xkb = &callia.keyboard.xkb;
    xkb_keysym_t sym = desk_keyboard_sym(xkb, key);
    if (sym == XKB_KEY_NoSymbol)
        return;
    unsigned mods = desk_keyboard_mods(xkb);
    char utf8[16] = "";
    if (xkb->state && !(mods & (DESK_MOD_CTRL | DESK_MOD_ALT | DESK_MOD_LOGO))) {
        xkb_state_key_get_utf8(xkb->state, key + 8, utf8, sizeof utf8);
        if ((unsigned char)utf8[0] < 0x20 || utf8[0] == 0x7f)
            utf8[0] = 0;
    }
    char name[64];
    key_name(sym, name, sizeof name);
    uint64_t focus = surface->widgets ? widgets_focus(surface->widgets) : 0;
    if (focus) {
        const char *text = NULL;
        int result = widgets_key(surface->widgets, &surface->tree, sym, mods, utf8[0] ? utf8 : NULL, &text);
        if (result != DESK_TEXT_IGNORED) {
            if (result == DESK_TEXT_CHANGED && text) {
                char *copy = strdup(text); /* The callback may build again, and the tree with it. */
                if (copy)
                    script_text(script, slot_of(surface), focus, "on_change", copy);
                free(copy);
            }
            surface_layout(surface);
            desk_window_redraw(&surface->window);
            return;
        }
        if (strcmp(name, "Return") == 0 && text) {
            char *copy = strdup(text);
            bool taken = copy && script_text(script, slot_of(surface), focus, "on_submit", copy);
            free(copy);
            if (taken)
                return;
        }
    }
    Node *path[MAX_PATH];
    int count = focus ? path_to(surface->tree.root, focus, path, 0, MAX_PATH) : 0;
    if (count == 0) {
        path[0] = surface->tree.root;
        count = 1;
    }
    /* Keys of the handlers first: a callback may build again and free the nodes. */
    uint64_t keys[MAX_PATH];
    int handlers = 0;
    for (int i = count - 1; i >= 0; --i) {
        if (path[i]->events & EVENT_KEY)
            keys[handlers++] = path[i]->key;
    }
    bool taken = false;
    for (int i = 0; i < handlers && !taken; ++i)
        taken = script_key(script, slot_of(surface), keys[i], name, mods, utf8);
    if (!taken)
        keyboard_default(surface, name, mods);
}

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard, uint32_t format, int32_t fd, uint32_t size)
{
    (void)data, (void)keyboard;
    int error = desk_keyboard_keymap(&callia.keyboard.xkb, format, fd, size);
    if (error)
        fprintf(stderr, "callia: can't use the keymap: %s\n", strerror(error));
    if (callia_greeter)
        services_changed(WATCH_GREETER); /* The layouts. */
}

int keyboard_layout_count(void)
{
    return callia.keyboard.xkb.keymap ? (int)xkb_keymap_num_layouts(callia.keyboard.xkb.keymap) : 0;
}

const char *keyboard_layout_name(int index)
{
    return index >= 0 && index < keyboard_layout_count()
               ? xkb_keymap_layout_get_name(callia.keyboard.xkb.keymap, (xkb_layout_index_t)index)
               : NULL;
}

int keyboard_layout_current(void)
{
    if (!callia.keyboard.xkb.state)
        return 0;
    for (int i = 0; i < keyboard_layout_count(); ++i)
        if (xkb_state_layout_index_is_active(callia.keyboard.xkb.state, (xkb_layout_index_t)i,
                                             XKB_STATE_LAYOUT_EFFECTIVE) > 0)
            return i;
    return 0;
}

bool keyboard_locked(const char *modifier)
{
    return callia.keyboard.xkb.state &&
           xkb_state_mod_name_is_active(callia.keyboard.xkb.state, modifier, XKB_STATE_MODS_LOCKED) > 0;
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *wl_surface,
                           struct wl_array *keys)
{
    (void)data, (void)keyboard, (void)serial, (void)keys;
    callia.keyboard.focus = surface_of(wl_surface);
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *wl_surface)
{
    (void)data, (void)keyboard, (void)serial, (void)wl_surface;
    callia.keyboard.focus = NULL;
    desk_repeat_cancel(&callia.keyboard.repeat);
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t time, uint32_t key,
                         uint32_t state)
{
    (void)data, (void)keyboard, (void)time;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        callia.input_serial = serial;
        keyboard_key_down(key);
        if (desk_keyboard_repeats(&callia.keyboard.xkb, key))
            desk_repeat_start(&callia.keyboard.repeat, key);
    } else {
        desk_repeat_release(&callia.keyboard.repeat, key);
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t depressed,
                               uint32_t latched, uint32_t locked, uint32_t group)
{
    (void)data, (void)keyboard, (void)serial;
    desk_keyboard_modifiers(&callia.keyboard.xkb, depressed, latched, locked, group);
    if (callia_greeter)
        services_changed(WATCH_GREETER); /* Caps Lock, Num Lock, the layout. */
    /* The Layer with the keyboard hears of it (the switcher: Alt let go).
       The compositor sends these right after enter too. */
    struct surface *surface = callia.keyboard.focus;
    if (surface && surface->component->script && surface->tree.root && (surface->tree.root->events & EVENT_MODS))
        script_mods(surface->component->script, slot_of(surface), surface->tree.root->key,
                    desk_keyboard_mods(&callia.keyboard.xkb));
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard, int32_t rate, int32_t delay)
{
    (void)data, (void)keyboard;
    desk_repeat_info(&callia.keyboard.repeat, rate, delay);
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

static void keyboard_release(void)
{
    if (callia.keyboard.keyboard)
        wl_keyboard_release(callia.keyboard.keyboard);
    callia.keyboard.keyboard = NULL;
    callia.keyboard.focus = NULL;
    desk_repeat_cancel(&callia.keyboard.repeat);
}

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t capabilities)
{
    (void)data;
    bool keyboard = capabilities & WL_SEAT_CAPABILITY_KEYBOARD;
    if (keyboard && !callia.keyboard.keyboard) {
        callia.keyboard.keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(callia.keyboard.keyboard, &keyboard_listener, NULL);
    } else if (!keyboard && callia.keyboard.keyboard) {
        keyboard_release();
    }
    bool has = capabilities & WL_SEAT_CAPABILITY_POINTER;
    if (has && !callia.pointer.pointer) {
        callia.pointer.pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(callia.pointer.pointer, &pointer_listener, NULL);
        if (callia.cursor_manager)
            callia.pointer.cursor = wp_cursor_shape_manager_v1_get_pointer(callia.cursor_manager, callia.pointer.pointer);
    } else if (!has && callia.pointer.pointer) {
        pointer_release();
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)data, (void)seat, (void)name;
}

static const struct wl_seat_listener seat_listener = {.capabilities = seat_capabilities, .name = seat_name};

/* Wayland */

static void output_geometry(void *data, struct wl_output *wl_output, int32_t x, int32_t y, int32_t width,
                            int32_t height, int32_t subpixel, const char *make, const char *model, int32_t transform)
{
    (void)data, (void)wl_output, (void)x, (void)y, (void)width, (void)height, (void)subpixel, (void)make,
        (void)model, (void)transform;
}

static void output_mode(void *data, struct wl_output *wl_output, uint32_t flags, int32_t width, int32_t height,
                        int32_t refresh)
{
    (void)data, (void)wl_output, (void)flags, (void)width, (void)height, (void)refresh;
}

static void output_done(void *data, struct wl_output *wl_output)
{
    (void)wl_output;
    struct output *output = data;
    if (output->ready)
        return;
    output->ready = true;
    struct component *component;
    wl_list_for_each(component, &callia.components, link) component_open_surfaces(component);
}

static void output_scale(void *data, struct wl_output *wl_output, int32_t factor)
{
    (void)data, (void)wl_output, (void)factor;
}

static void output_handle_name(void *data, struct wl_output *wl_output, const char *name)
{
    (void)wl_output;
    struct output *output = data;
    free(output->name);
    output->name = strdup(name);
}

static void output_description(void *data, struct wl_output *wl_output, const char *description)
{
    (void)data, (void)wl_output, (void)description;
}

static void xdg_output_position(void *data, struct zxdg_output_v1 *xdg, int32_t x, int32_t y)
{
    (void)data, (void)xdg, (void)x, (void)y;
}

static void xdg_output_size(void *data, struct zxdg_output_v1 *xdg, int32_t width, int32_t height)
{
    (void)xdg;
    struct output *output = data;
    if (width == output->logical_width && height == output->logical_height)
        return;
    output->logical_width = width;
    output->logical_height = height;
    /* Images placed on the screen move with it; screen.width and .height
       read it. */
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        if (component->script)
            script_touch(component->script, WATCH_SCREEN);
        struct surface *surface;
        wl_list_for_each(surface, &component->surfaces, link) {
            if (surface->output == output)
                desk_window_redraw(&surface->window);
        }
    }
}

static void xdg_output_done(void *data, struct zxdg_output_v1 *xdg)
{
    (void)data, (void)xdg;
}

static void xdg_output_name(void *data, struct zxdg_output_v1 *xdg, const char *name)
{
    (void)data, (void)xdg, (void)name;
}

static void xdg_output_description(void *data, struct zxdg_output_v1 *xdg, const char *description)
{
    (void)data, (void)xdg, (void)description;
}

static const struct zxdg_output_v1_listener xdg_output_listener = {
    .logical_position = xdg_output_position,
    .logical_size = xdg_output_size,
    .done = xdg_output_done,
    .name = xdg_output_name,
    .description = xdg_output_description,
};

static void output_watch_size(struct output *output)
{
    if (output->xdg || !callia.xdg_output_manager)
        return;
    output->xdg = zxdg_output_manager_v1_get_xdg_output(callia.xdg_output_manager, output->wl_output);
    if (output->xdg)
        zxdg_output_v1_add_listener(output->xdg, &xdg_output_listener, output);
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
    .name = output_handle_name,
    .description = output_description,
};

static void output_destroy(struct output *output)
{
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        struct surface *surface, *next;
        wl_list_for_each_safe(surface, next, &component->surfaces, link) {
            if (surface->output == output)
                surface_destroy(surface);
        }
    }
    compositor_output_remove(output->wl_output);
    if (output->xdg)
        zxdg_output_v1_destroy(output->xdg);
    if (wl_output_get_version(output->wl_output) >= WL_OUTPUT_RELEASE_SINCE_VERSION)
        wl_output_release(output->wl_output);
    else
        wl_output_destroy(output->wl_output);
    wl_list_remove(&output->link);
    free(output->name);
    free(output);
}

/* xdg-activation: a token from the user's last key or click, for an app
   started from the launcher or the bar, so the compositor gives it the
   focus. */
static struct xdg_activation_v1 *activation;

static void token_done(void *data, struct xdg_activation_token_v1 *token, const char *text)
{
    (void)token;
    char **out = data;
    free(*out);
    *out = strdup(text);
}

static const struct xdg_activation_token_v1_listener token_listener = {.done = token_done};

struct wl_seat *callia_seat(void)
{
    return callia.seat;
}

struct wl_shm *callia_shm(void)
{
    return callia.globals.shm;
}

/* The token, or NULL without xdg-activation. Asked for on a queue of its
   own, so waiting for it dispatches nothing else. */
char *activation_token(void)
{
    if (!activation)
        return NULL;
    struct wl_event_queue *queue = wl_display_create_queue(callia.display);
    struct xdg_activation_v1 *wrapper = wl_proxy_create_wrapper(activation);
    if (!queue || !wrapper) {
        if (queue)
            wl_event_queue_destroy(queue);
        return NULL;
    }
    wl_proxy_set_queue((struct wl_proxy *)wrapper, queue);
    struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    char *text = NULL;
    xdg_activation_token_v1_add_listener(token, &token_listener, &text);
    if (callia.seat && callia.input_serial)
        xdg_activation_token_v1_set_serial(token, callia.input_serial, callia.seat);
    struct surface *focus = callia.keyboard.focus ? callia.keyboard.focus : callia.pointer.focus;
    if (focus && focus->window.surface)
        xdg_activation_token_v1_set_surface(token, focus->window.surface);
    xdg_activation_token_v1_commit(token);
    while (!text && wl_display_roundtrip_queue(callia.display, queue) > 0)
        ;
    xdg_activation_token_v1_destroy(token);
    wl_event_queue_destroy(queue);
    return text;
}

/* Which GPU vendor's EGL to load. glvnd loads every vendor it knows (here
   NVIDIA's and Mesa's) and asks each in turn, and NVIDIA's costs about
   100 MB resident even when it declines. The compositor says which device
   it draws with (linux-dmabuf's default feedback, its main device): when
   that isn't NVIDIA's, only Mesa's is loaded. */
static struct zwp_linux_dmabuf_v1 *dmabuf;
static char **callia_argv; /* For starting again. */
static dev_t main_device;
static bool main_device_known;

static void feedback_done(void *data, struct zwp_linux_dmabuf_feedback_v1 *f) { (void)data, (void)f; }
static void feedback_format_table(void *data, struct zwp_linux_dmabuf_feedback_v1 *f, int32_t fd, uint32_t size)
{
    (void)data, (void)f, (void)size;
    close(fd);
}
static void feedback_main_device(void *data, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *device)
{
    (void)data, (void)f;
    if (device->size == sizeof main_device) {
        memcpy(&main_device, device->data, sizeof main_device);
        main_device_known = true;
    }
}
static void feedback_tranche_done(void *data, struct zwp_linux_dmabuf_feedback_v1 *f) { (void)data, (void)f; }
static void feedback_tranche_target_device(void *data, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *d)
{
    (void)data, (void)f, (void)d;
}
static void feedback_tranche_formats(void *data, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *i)
{
    (void)data, (void)f, (void)i;
}
static void feedback_tranche_flags(void *data, struct zwp_linux_dmabuf_feedback_v1 *f, uint32_t flags)
{
    (void)data, (void)f, (void)flags;
}
static const struct zwp_linux_dmabuf_feedback_v1_listener feedback_listener = {
    .done = feedback_done,
    .format_table = feedback_format_table,
    .main_device = feedback_main_device,
    .tranche_done = feedback_tranche_done,
    .tranche_target_device = feedback_tranche_target_device,
    .tranche_formats = feedback_tranche_formats,
    .tranche_flags = feedback_tranche_flags,
};

/* Mesa's vendor file, when the compositor's device is someone else's than
   NVIDIA's and the user hasn't chosen; NULL to leave glvnd to it. */
static const char *egl_vendor_for_compositor(struct wl_display *display)
{
    if (getenv("__EGL_VENDOR_LIBRARY_FILENAMES") || getenv("__EGL_VENDOR_LIBRARY_DIRS") || !dmabuf ||
        getenv("CALLIA_EGL_ALL"))
        return NULL;
    struct zwp_linux_dmabuf_feedback_v1 *feedback = zwp_linux_dmabuf_v1_get_default_feedback(dmabuf);
    zwp_linux_dmabuf_feedback_v1_add_listener(feedback, &feedback_listener, NULL);
    wl_display_roundtrip(display);
    zwp_linux_dmabuf_feedback_v1_destroy(feedback);
    zwp_linux_dmabuf_v1_destroy(dmabuf);
    dmabuf = NULL;
    if (!main_device_known)
        return NULL;
    char link[PATH_MAX], driver[PATH_MAX];
    snprintf(link, sizeof link, "/sys/dev/char/%u:%u/device/driver", major(main_device), minor(main_device));
    ssize_t n = readlink(link, driver, sizeof driver - 1);
    if (n <= 0)
        return NULL;
    driver[n] = '\0';
    const char *name = strrchr(driver, '/');
    name = name ? name + 1 : driver;
    if (strncmp(name, "nvidia", 6) == 0)
        return NULL;
    static const char *const mesa[] = {"/usr/share/glvnd/egl_vendor.d/50_mesa.json",
                                       "/etc/glvnd/egl_vendor.d/50_mesa.json",
                                       "/usr/local/share/glvnd/egl_vendor.d/50_mesa.json"};
    for (size_t i = 0; i < sizeof mesa / sizeof *mesa; ++i) {
        if (access(mesa[i], R_OK) == 0)
            return mesa[i];
    }
    return NULL;
}

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                            uint32_t version)
{
    (void)data;
    if (desk_globals_bind(&callia.globals, registry, name, interface, version))
        return;
    if (capture_bind(registry, name, interface, version))
        return;
    if (compositor_bind(registry, name, interface, version))
        return;
    if (strcmp(interface, wl_seat_interface.name) == 0 && !callia.seat) {
        callia.seat = wl_registry_bind(registry, name, &wl_seat_interface, version < 8 ? version : 8);
        callia.seat_global = name;
        wl_seat_add_listener(callia.seat, &seat_listener, NULL);
    } else if (strcmp(interface, zwp_linux_dmabuf_v1_interface.name) == 0 && version >= 4 && !dmabuf) {
        dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, 4);
    } else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0 && !callia.cursor_manager) {
        callia.cursor_manager = wl_registry_bind(registry, name, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (strcmp(interface, xdg_activation_v1_interface.name) == 0 && !activation) {
        activation = wl_registry_bind(registry, name, &xdg_activation_v1_interface, 1);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0 && !callia.layer_shell) {
        callia.layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        struct output *output = calloc(1, sizeof *output);
        if (!output)
            return;
        output->global = name;
        output->wl_output = wl_registry_bind(registry, name, &wl_output_interface, version < 4 ? version : 4);
        wl_output_add_listener(output->wl_output, &output_listener, output);
        compositor_output_add(output->wl_output);
        wl_list_insert(callia.outputs.prev, &output->link);
        output_watch_size(output);
    } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0 && !callia.xdg_output_manager) {
        callia.xdg_output_manager =
            wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, version < 3 ? version : 3);
        struct output *output;
        wl_list_for_each(output, &callia.outputs, link) output_watch_size(output);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data, (void)registry;
    if (callia.seat && name == callia.seat_global) {
        pointer_release();
        wl_seat_destroy(callia.seat);
        callia.seat = NULL;
        return;
    }
    struct output *output;
    wl_list_for_each(output, &callia.outputs, link) {
        if (output->global == name) {
            output_destroy(output);
            return;
        }
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

/* Starting */
/* Starting */

static char *components_directory(void)
{
    const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char *path = NULL;
    if (config && config[0] == '/')
        return asprintf(&path, "%s/callia", config) < 0 ? NULL : path;
    if (home && home[0])
        return asprintf(&path, "%s/.config/callia", home) < 0 ? NULL : path;
    return NULL;
}

/* Whether name is one of the lines of list. */
/* FNV-1a, to tell whether a shipped component is still as callia wrote it. */
static uint64_t content_hash(const void *bytes, size_t size)
{
    uint64_t hash = 0xcbf29ce484222325u;
    for (size_t i = 0; i < size; ++i)
        hash = (hash ^ ((const unsigned char *)bytes)[i]) * 0x100000001b3u;
    return hash;
}

/* Versions shipped before .shipped kept hashes (0.1 to 0.4): a file that
   is one of these is unedited. Later versions' hashes are in .shipped. */
static const uint64_t earlier_versions[] = {
    0xae5a36e2c204ff81u, 0xe37c6d035d165799u, 0x130cb9b55cbe9d16u, 0x0aeb0346cb13e3bcu, /* bar.lua */
    0x5e49b00faa67d38bu, /* launcher.lua */
    0xefe373273b216aa2u, /* osd.lua */
};

struct shipped_entry {
    char name[128];
    uint64_t hash; /* Of what callia last wrote; 0 when not known. */
};

/* The file's hash, or false when it can't be read (gone, too big). */
static bool file_hash(const char *path, uint64_t *hash)
{
    FILE *stream = fopen(path, "rb");
    if (!stream)
        return false;
    uint64_t h = 0xcbf29ce484222325u;
    int c;
    while ((c = getc(stream)) != EOF)
        h = (h ^ (unsigned char)c) * 0x100000001b3u;
    bool ok = !ferror(stream);
    fclose(stream);
    *hash = h;
    return ok;
}

static bool unedited(uint64_t now, uint64_t written)
{
    if (written)
        return now == written;
    for (size_t i = 0; i < sizeof earlier_versions / sizeof *earlier_versions; ++i) {
        if (now == earlier_versions[i])
            return true;
    }
    return false;
}

/* .shipped's entries, at most 64; false when it can't be read. */
static bool shipped_list(const char *list_path, struct shipped_entry *entries, size_t *count)
{
    *count = 0;
    FILE *stream = fopen(list_path, "r");
    if (!stream)
        return false;
    char line[256];
    while (*count < 64 && fgets(line, sizeof line, stream)) {
        if (line[0] == '#' || line[0] == '\n')
            continue;
        struct shipped_entry entry = {0};
        unsigned long long hash = 0;
        if (sscanf(line, "%127s %llx", entry.name, &hash) >= 1) {
            entry.hash = hash;
            entries[(*count)++] = entry;
        }
    }
    fclose(stream);
    return true;
}

/* .types/ holds the annotations for lua-language-server, replaced when
   they differ from this callia's; .luarc.json points the server at them
   and is written only when there's none, since it's yours to change. */
static void write_types(const char *directory)
{
    char *types = NULL;
    if (asprintf(&types, "%s/.types", directory) < 0)
        return;
    mkdir(types, 0755);
    for (size_t i = 0; i < sizeof type_files / sizeof *type_files; ++i) {
        char *path = NULL;
        uint64_t now;
        if (asprintf(&path, "%s/%s", types, type_files[i].name) < 0)
            continue;
        if (!file_hash(path, &now) || now != content_hash(type_files[i].bytes, type_files[i].size)) {
            DeskAtomic atomic;
            if (desk_atomic_open(&atomic, path, 0644) == 0) {
                fwrite(type_files[i].bytes, 1, type_files[i].size, atomic.file);
                if (desk_atomic_commit(&atomic, true) != 0)
                    fprintf(stderr, "callia: can't write %s\n", path);
                desk_atomic_abort(&atomic);
            }
        }
        free(path);
    }
    free(types);
    static const char luarc[] = "{\n"
                                "  \"runtime.version\": \"Lua 5.4\",\n"
                                "  \"workspace.library\": [\".types\"],\n"
                                "  \"workspace.checkThirdParty\": false\n"
                                "}\n";
    char *path = NULL;
    if (asprintf(&path, "%s/.luarc.json", directory) >= 0) {
        int error = desk_write_default(path, (const unsigned char *)luarc, sizeof luarc - 1);
        if (error && error != EEXIST)
            fprintf(stderr, "callia: can't write %s: %s\n", path, strerror(error));
        free(path);
    }
}

/* The shipped components go into the directory: each is written once, and
   .shipped lists those that were with the hash of what was written. A new
   callia adds the components it brings, replaces the ones still as an
   earlier callia wrote them with its own versions, and leaves alone the
   ones you edited or deleted. A directory from before .shipped counts as
   having had bar.lua. */
static void write_defaults(const char *directory)
{
    struct stat st;
    bool fresh = stat(directory, &st) != 0;
    char *list_path = NULL;
    if (asprintf(&list_path, "%s/.shipped", directory) < 0)
        return;
    struct shipped_entry entries[64];
    size_t count = 0;
    bool listed = shipped_list(list_path, entries, &count);
    if (!listed && !fresh)
        entries[count++] = (struct shipped_entry){"bar.lua", 0};
    bool changed = !listed;
    char *apps = NULL;
    if (asprintf(&apps, "%s/apps", directory) >= 0) {
        mkdir(directory, 0755);
        mkdir(apps, 0755); /* The shipped apps go in it. */
        free(apps);
    }
    for (size_t i = 0; i < sizeof shipped / sizeof *shipped; ++i) {
        uint64_t ours = content_hash(shipped[i].bytes, shipped[i].size);
        struct shipped_entry *entry = NULL;
        for (size_t j = 0; j < count; ++j) {
            if (strcmp(entries[j].name, shipped[i].name) == 0)
                entry = &entries[j];
        }
        if (entry && entry->hash == ours)
            continue; /* Up to date, or edited back to it. */
        char *path = NULL;
        if (asprintf(&path, "%s/%s", directory, shipped[i].name) < 0)
            continue;
        uint64_t now;
        if (!entry) {
            /* New to this directory: written unless a file of that name is there. */
            int error = desk_write_default(path, shipped[i].bytes, shipped[i].size);
            if (error == 0)
                fprintf(stderr, "callia: wrote %s\n", path);
            else if (error != EEXIST)
                fprintf(stderr, "callia: can't write %s: %s\n", path, strerror(error));
            if ((error == 0 || error == EEXIST) && count < 64) {
                entries[count] = (struct shipped_entry){0};
                snprintf(entries[count].name, sizeof entries[count].name, "%s", shipped[i].name);
                /* One that was there already is someone's own: never replaced. */
                entries[count++].hash = error == 0 ? ours : 1;
                changed = true;
            }
        } else if (file_hash(path, &now) && unedited(now, entry->hash)) {
            DeskAtomic atomic;
            if (desk_atomic_open(&atomic, path, 0644) == 0) {
                fwrite(shipped[i].bytes, 1, shipped[i].size, atomic.file);
                if (desk_atomic_commit(&atomic, true) == 0) {
                    fprintf(stderr, "callia: updated %s to this callia's version\n", path);
                    entry->hash = ours;
                    changed = true;
                } else {
                    fprintf(stderr, "callia: can't update %s\n", path);
                }
                desk_atomic_abort(&atomic);
            }
        } else if (access(path, F_OK) == 0) {
            fprintf(stderr, "callia: %s is edited, so this callia's version isn't put in its place; "
                            "delete it and its line in .shipped to get the new one\n", path);
        }
        free(path);
    }
    write_types(directory);
    DeskAtomic atomic;
    if (changed && desk_atomic_open(&atomic, list_path, 0644) == 0) {
        fputs("# Shipped components callia has written here, with the hash of what it wrote.\n"
              "# One still as written is updated with callia; an edited or deleted one is left.\n", atomic.file);
        for (size_t j = 0; j < count; ++j)
            fprintf(atomic.file, "%s %016llx\n", entries[j].name, (unsigned long long)entries[j].hash);
        if (desk_atomic_commit(&atomic, true) != 0)
            fprintf(stderr, "callia: can't write %s\n", list_path);
        desk_atomic_abort(&atomic);
    }
    free(list_path);
}

/* callia --defaults: how the directory's components stand against the
   shipped ones; with a name, its differences (diff -u, shipped first) or,
   with print, the shipped version itself. Returns diff's kind of status:
   0 the same, 1 different, 2 trouble. */
static int defaults_report(const char *directory, const char *name, bool print)
{
    if (name) {
        size_t n = strlen(name);
        bool lua = n > 4 && strcmp(name + n - 4, ".lua") == 0;
        for (size_t i = 0; i < sizeof shipped / sizeof *shipped; ++i) {
            const char *candidate = shipped[i].name;
            const char *base = strncmp(candidate, "apps/", 5) == 0 ? candidate + 5 : candidate;
            size_t m = strlen(candidate), b = strlen(base);
            bool match = strcmp(candidate, name) == 0 || strcmp(base, name) == 0 ||
                         (!lua && ((m == n + 4 && strncmp(candidate, name, n) == 0) ||
                                   (b == n + 4 && strncmp(base, name, n) == 0)));
            if (!match)
                continue;
            if (print) {
                fwrite(shipped[i].bytes, 1, shipped[i].size, stdout);
                return fflush(stdout) == 0 ? 0 : 2;
            }
            char *path = NULL, *label = NULL;
            if (asprintf(&path, "%s/%s", directory, candidate) < 0)
                return 2;
            if (access(path, F_OK) != 0) {
                printf("%s isn't there: callia writes the shipped one when it starts if .shipped doesn't list it\n",
                       path);
                free(path);
                return 1;
            }
            int fd = memfd_create("shipped", MFD_CLOEXEC);
            if (fd < 0 || write(fd, shipped[i].bytes, shipped[i].size) != (ssize_t)shipped[i].size ||
                asprintf(&label, "shipped/%s", candidate) < 0) {
                fprintf(stderr, "callia: %s\n", strerror(errno));
                free(path);
                return 2;
            }
            fflush(stdout);
            pid_t pid = fork();
            if (pid == 0) {
                lseek(fd, 0, SEEK_SET);
                dup2(fd, STDIN_FILENO);
                execlp("diff", "diff", "-u", "--label", label, "--label", path, "-", path, (char *)NULL);
                fprintf(stderr, "callia: can't run diff: %s\n", strerror(errno));
                _exit(2);
            }
            int status = 2;
            if (pid > 0 && waitpid(pid, &status, 0) == pid)
                status = WIFEXITED(status) ? WEXITSTATUS(status) : 2;
            else
                status = 2;
            close(fd);
            free(label);
            free(path);
            return status;
        }
        fprintf(stderr, "callia: %s isn't a shipped component; `callia --defaults` lists them\n", name);
        return 2;
    }
    char *list_path = NULL;
    if (asprintf(&list_path, "%s/.shipped", directory) < 0)
        return 2;
    struct shipped_entry entries[64];
    size_t count = 0;
    shipped_list(list_path, entries, &count);
    free(list_path);
    printf("In %s, against callia %s:\n", directory, CALLIA_VERSION);
    int status = 0;
    for (size_t i = 0; i < sizeof shipped / sizeof *shipped; ++i) {
        const struct shipped_entry *entry = NULL;
        for (size_t j = 0; j < count; ++j) {
            if (strcmp(entries[j].name, shipped[i].name) == 0)
                entry = &entries[j];
        }
        char *path = NULL;
        if (asprintf(&path, "%s/%s", directory, shipped[i].name) < 0)
            return 2;
        uint64_t now, ours = content_hash(shipped[i].bytes, shipped[i].size);
        bool there = file_hash(path, &now);
        const char *how;
        if (!there && access(path, F_OK) == 0)
            how = "can't be read";
        else if (!there)
            how = entry ? "deleted: stays away until its line in .shipped goes" : "not there: written at the next start";
        else if (now == ours)
            how = "as shipped";
        else if (entry && entry->hash != 1 && unedited(now, entry->hash))
            how = "an earlier callia's, unedited: updated at the next start";
        else if (entry && entry->hash == 1)
            how = "yours: it was there before callia wrote one";
        else
            how = "edited";
        if (now != ours)
            status = 1;
        printf("  %-24s %s\n", shipped[i].name, how);
        free(path);
    }
    /* Components of your own: neither shipped nor listed. */
    const char *subdirectories[] = {"", "apps/"};
    for (size_t k = 0; k < 2; ++k) {
        char *where = NULL;
        if (asprintf(&where, "%s/%s", directory, subdirectories[k]) < 0)
            return 2;
        DIR *folder = opendir(where);
        free(where);
        if (!folder)
            continue;
        struct dirent *d;
        while ((d = readdir(folder))) {
            size_t n = strlen(d->d_name);
            if (d->d_name[0] == '.' || n < 5 || strcmp(d->d_name + n - 4, ".lua") != 0)
                continue;
            char name_here[300];
            snprintf(name_here, sizeof name_here, "%s%s", subdirectories[k], d->d_name);
            bool known = false;
            for (size_t i = 0; i < sizeof shipped / sizeof *shipped; ++i)
                known = known || strcmp(shipped[i].name, name_here) == 0;
            if (!known)
                printf("  %-24s your own\n", name_here);
        }
        closedir(folder);
    }
    return status;
}

static void component_surfaces_update(struct component *component)
{
    struct surface *surface, *following;
    wl_list_for_each_safe(surface, following, &component->surfaces, link) {
        struct surface *popup = surface->popup;
        if (popup && popup->closed && !popup->leaving && popup_stand_in(popup)) {
            /* Dismissed by the compositor: its exit plays on a stand-in. */
        } else if (popup && (popup->closed || popup->closing)) {
            surface_destroy(popup);
        } else if (popup) {
            if (popup->rows_wanted) {
                /* Built into the popup: drawn there, or the rows a fling
                   ends on wait for the next thing that redraws it. */
                popup->rows_wanted = false;
                if (surface->component->script)
                    script_touch(surface->component->script, WATCH_ROWS);
                if (surface_build(surface) && surface->popup)
                    desk_window_redraw(&surface->popup->window);
            }
            if (surface->popup)
                desk_window_update(&surface->popup->window);
        }
        if (surface->rows_wanted && !surface->closed && !surface->closing) {
            surface->rows_wanted = false;
            if (surface->component->script)
                script_touch(surface->component->script, WATCH_ROWS);
            if (surface_build(surface))
                desk_window_redraw(&surface->window);
        }
        if (!surface->closed && !surface->closing)
            desk_window_update(&surface->window);
        /* Closed by the compositor, or its exit's last frame was just drawn. */
        if (surface->closed || surface->closing)
            surface_destroy(surface);
    }
}

static void surfaces_update(void)
{
    struct component *component, *next;
    wl_list_for_each_safe(component, next, &callia.components, link) component_surfaces_update(component);
    component_surfaces_update(&callia.errors);
}

/* Make room for count more pollfds after used. */
static struct pollfd *fds_reserve(size_t used, size_t count)
{
    if (used + count > callia.fd_capacity) {
        size_t capacity = (used + count) * 2;
        struct pollfd *grown = realloc(callia.fds, capacity * sizeof *grown);
        if (!grown)
            return NULL;
        callia.fds = grown;
        callia.fd_capacity = capacity;
    }
    return callia.fds + used;
}

/* The poll timeout in milliseconds: the soonest of the error panel's end,
   the clock's next turn and every script's next timer. */
/* callia.send's messages, waiting for the loop. */
struct posted {
    int count;
    char **words; /* One allocation, the strings after the pointers. */
};

static struct {
    struct posted *items;
    size_t count;
} posted;

bool components_post(int count, char **words)
{
    size_t bytes = (size_t)count * sizeof(char *);
    for (int i = 0; i < count; ++i)
        bytes += strlen(words[i]) + 1;
    struct posted *grown = realloc(posted.items, (posted.count + 1) * sizeof *grown);
    if (!grown)
        return false;
    posted.items = grown;
    char **copy = malloc(bytes);
    if (!copy)
        return false;
    char *at = (char *)(copy + count);
    for (int i = 0; i < count; ++i) {
        size_t n = strlen(words[i]) + 1;
        memcpy(at, words[i], n);
        copy[i] = at;
        at += n;
    }
    posted.items[posted.count++] = (struct posted){count, copy};
    return true;
}

static void deliver_posted(void)
{
    /* Messages these post wait for the next turn. */
    size_t count = posted.count;
    struct posted *items = posted.items;
    posted.items = NULL;
    posted.count = 0;
    for (size_t i = 0; i < count; ++i) {
        char reply[256];
        if (!components_message(items[i].count, items[i].words, reply, sizeof reply))
            fprintf(stderr, "callia: callia.send to %s: %s\n", items[i].words[0], reply);
        free(items[i].words);
    }
    free(items);
}

static int loop_timeout(void)
{
    if (posted.count)
        return 0;
    double now = now_seconds(), soonest = -1;
    if (callia.errors_until > 0)
        soonest = callia.errors_until;
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        if (component->script && (script_dirty(component->script) || script_effects_pending(component->script)))
            return 0; /* A handler changed something: build it now. */
        double deadline = component->script ? script_deadline(component->script) : -1;
        if (deadline >= 0 && (soonest < 0 || deadline < soonest))
            soonest = deadline;
    }
    double services[] = {battery_deadline(), status_deadline(now), audio_deadline(), notifications_deadline(),
                         callia_greeter ? -1 : media_deadline(),
                        polkit_deadline(), wallpaper_deadline(), callia_greeter ? greetd_deadline() : -1,
                         calendar_deadline(), fs_deadline()};
    for (size_t i = 0; i < sizeof services / sizeof *services; ++i) {
        if (services[i] >= 0 && (soonest < 0 || services[i] < soonest))
            soonest = services[i];
    }
    int timeout = 30000;
    if (soonest >= 0) {
        double left = soonest - now;
        timeout = left <= 0 ? 0 : left > 30 ? 30000 : (int)(left * 1000) + 1;
    }
    int clock = clock_timeout();
    if (clock >= 0 && clock < timeout)
        timeout = clock;
    return timeout;
}

/* `callia msg NAME WORD...`: NAME.lua's callia.on_message gets the words. */
bool components_message(int count, char **words, char *reply, size_t size)
{
    char name[PATH_MAX];
    snprintf(name, sizeof name, "%s.lua", words[0]);
    struct component *component;
    wl_list_for_each(component, &callia.components, link) {
        if (strcmp(component->name, name) != 0)
            continue;
        if (!component->script) {
            snprintf(reply, size, "%s didn't load: %s", name, component->error ? component->error : "see the log");
            return false;
        }
        if (count == 1) { /* Just the name: is it there? */
            snprintf(reply, size, "ok");
            return true;
        }
        if (!script_message(component->script, count - 1, words + 1)) {
            snprintf(reply, size, "%s takes no messages: it has no callia.on_message", name);
            return false;
        }
        const char *message = script_take_error(component->script);
        if (message) {
            set_error(component, message, true);
            snprintf(reply, size, "%s", message);
            return false;
        }
        snprintf(reply, size, "ok");
        return true;
    }
    snprintf(reply, size, "there's no %s in %s", name, callia.directory);
    return false;
}

static int run(const char *directory, const char *app)
{
    callia.applied_mode = -1; /* The portal hasn't been told yet. */
    char problem[512];
    callia_app = app != NULL;
    if (!callia_app && !callia_greeter) { /* `callia msg` talks to the shell. */
        int listening = ipc_start(problem, sizeof problem);
        if (listening < 0) {
            fprintf(stderr, "callia: %s\n", problem);
            return 1;
        }
        if (listening == 0)
            fprintf(stderr, "callia: %s\n", problem);
    }
    callia.directory = strdup(directory);
    callia_config_directory = callia.directory;
    if (asprintf(&callia.lib_directory, "%s/lib", directory) >= 0)
        callia_lib_directory = callia.lib_directory;
    if (callia_app && (asprintf(&callia.app_file, "%s.lua", app) < 0 ||
                      asprintf(&callia.app_directory, "%s/apps", directory) < 0)) {
        fprintf(stderr, "callia: out of memory\n");
        return 1;
    }
    if (callia_app) {
        /* With no file there's no window to show: say so and stop, rather
           than run with nothing on screen. */
        char *path = NULL;
        if (asprintf(&path, "%s/%s", callia.app_directory, callia.app_file) >= 0 && access(path, F_OK) != 0) {
            fprintf(stderr,
                    "callia: there's no %s; if callia ships it, delete its line in %s/.shipped and start the "
                    "shell again to get it back\n",
                    path, directory);
            free(path);
            return 1;
        }
        free(path);
    }
    wl_list_init(&callia.outputs);
    wl_list_init(&callia.components);
    wl_list_init(&callia.errors.surfaces);
    callia.errors.name = "";
    callia.errors.anims = anim_new();
    /* The greeter user has no palette: a test shows the same colours. */
    callia.palette_path = callia_greeter ? NULL : desk_palette_path();
    config_load();
    theme_load();
    callia.second = time(NULL);
    callia.minute = (long)(callia.second / 60);

    callia.display = wl_display_connect(NULL);
    if (!callia.display) {
        fprintf(stderr, "callia: can't connect to the Wayland display\n");
        return 1;
    }
    callia.registry = wl_display_get_registry(callia.display);
    wl_registry_add_listener(callia.registry, &registry_listener, NULL);
    wl_display_roundtrip(callia.display);
    const char *missing = desk_globals_missing(&callia.globals);
    if (missing || (!callia.layer_shell && !callia_app)) {
        fprintf(stderr, "callia: the compositor has no %s\n", missing ? missing : "wlr-layer-shell");
        return 1;
    }
    char error[256];
    /* Only for loading EGL: what callia starts keeps glvnd's own choice. */
    const char *vendor = egl_vendor_for_compositor(callia.display);
    if (vendor)
        setenv("__EGL_VENDOR_LIBRARY_FILENAMES", vendor, 1);
    bool rendering = render_init(callia.display, error, sizeof error);
    if (vendor)
        unsetenv("__EGL_VENDOR_LIBRARY_FILENAMES");
    if (!rendering && vendor) {
        /* Mesa's alone couldn't: again with every vendor (glvnd loads them once a process). */
        fprintf(stderr, "callia: %s with Mesa's EGL alone; starting again with every vendor's\n", error);
        setenv("CALLIA_EGL_ALL", "1", 1);
        execv("/proc/self/exe", callia_argv);
    }
    unsetenv("CALLIA_EGL_ALL");
    if (!rendering) {
        fprintf(stderr, "callia: %s\n", error);
        return 1;
    }

    /* The greeter doesn't reload: its theme is installed, not edited here.
       A test does, as the theme's written. */
    bool watching = !callia_greeter || callia_greeter_mode == GREETER_TEST;
    callia.inotify = watching ? inotify_init1(IN_NONBLOCK | IN_CLOEXEC) : -1;
    if (watching && (callia.inotify < 0 ||
                            inotify_add_watch(callia.inotify, callia.directory,
                                              IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE | IN_DELETE_SELF) < 0))
        fprintf(stderr, "callia: can't watch %s, so saving won't reload: %s\n", callia.directory, strerror(errno));
    if (callia_app && callia.inotify >= 0) {
        callia.app_watch = inotify_add_watch(callia.inotify, callia.app_directory,
                                            IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE);
        if (callia.app_watch < 0)
            fprintf(stderr, "callia: can't watch %s, so saving won't reload: %s\n", callia.app_directory,
                    strerror(errno));
    }
    callia.lib_watch = -1;
    if (callia.inotify >= 0 && callia.lib_directory) { /* Only when there is one. */
        callia.lib_watch = inotify_add_watch(callia.inotify, callia.lib_directory,
                                            IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE);
    }
    callia.palette_watch.fd = -1;
    if (callia.palette_path)
        desk_watch_open(&callia.palette_watch, callia.palette_path);

    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigprocmask(SIG_BLOCK, &signals, NULL);
    int signal_fd = signalfd(-1, &signals, SFD_NONBLOCK | SFD_CLOEXEC);
    signal(SIGPIPE, SIG_IGN);

    if (!callia_greeter && !audio_start())
        fprintf(stderr, "callia: can't start libpulse: audio won't show\n");
    if (desk_keyboard_open(&callia.keyboard.xkb) != 0 || desk_repeat_open(&callia.keyboard.repeat) != 0)
        fprintf(stderr, "callia: can't set up the keyboard\n");
    battery_start();
    if (!callia_app && !callia_greeter) { /* One notification server and one wallpaper: the shell's. */
        notifications_start();
        wallpaper_start();
        calendar_reminders();
    } else if (callia_app) {
        wallpaper_watch();
    }
    if (!callia_greeter) { /* The greeter has none of the session's buses. */
        status_dispatch(now_seconds());
        notifications_dispatch(now_seconds());
        media_dispatch(now_seconds());
        polkit_dispatch(now_seconds(), 0);
    }
    wl_display_roundtrip(callia.display); /* Outputs' names, done events and the compositor's state. */
    if (callia_greeter)
        greetd_keyboard();
    callia.running = true;
    components_scan();
    errors_update();

    enum { FD_DISPLAY, FD_INOTIFY, FD_PALETTE, FD_SIGNAL, FD_AUDIO, FD_BATTERY, FD_REPEAT, FD_IPC, FD_NOTIFY, FD_WALLPAPER, FD_GALLERY,
           FD_GREETD, FD_OPTIONS, FD_OPTIONS_USER, FD_OPTIONS_LOCAL, FD_POLKIT, FD_POLKIT_HELPER, FD_MEDIA, FD_CALENDAR, FD_FS, FD_FS_WATCH, FD_FS_MOUNTS, FD_FS_JOBS, FD_STATUS, FD_FIXED = FD_STATUS + STATUS_FDS };
    int status = 0;
    while (callia.running) {
        surfaces_update();
        pointer_update(); /* What's under the pointer may have moved. */
        while (wl_display_prepare_read(callia.display) != 0)
            wl_display_dispatch_pending(callia.display);
        if (wl_display_flush(callia.display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(callia.display);
            fprintf(stderr, "callia: lost the Wayland display\n");
            status = 1;
            break;
        }
        struct pollfd *fds = fds_reserve(0, FD_FIXED);
        if (!fds) {
            wl_display_cancel_read(callia.display);
            status = 1;
            break;
        }
        fds[FD_DISPLAY] = (struct pollfd){wl_display_get_fd(callia.display), POLLIN, 0};
        fds[FD_INOTIFY] = (struct pollfd){callia.inotify, POLLIN, 0};
        fds[FD_PALETTE] = (struct pollfd){callia.palette_watch.fd, POLLIN, 0};
        fds[FD_SIGNAL] = (struct pollfd){signal_fd, POLLIN, 0};
        fds[FD_AUDIO] = (struct pollfd){audio_fd(), POLLIN, 0};
        fds[FD_BATTERY] = (struct pollfd){battery_fd(), POLLIN, 0};
        fds[FD_REPEAT] = (struct pollfd){callia.keyboard.repeat.fd, POLLIN, 0};
        fds[FD_IPC] = (struct pollfd){ipc_fd(), POLLIN, 0};
        status_pollfds(fds + FD_STATUS);
        notifications_pollfd(&fds[FD_NOTIFY]);
        if (callia_greeter)
            fds[FD_MEDIA] = (struct pollfd){-1, 0, 0};
        else
            media_pollfd(&fds[FD_MEDIA]);
        polkit_pollfds(&fds[FD_POLKIT]);
        wallpaper_pollfd(&fds[FD_WALLPAPER]);
        calendar_pollfd(&fds[FD_CALENDAR]);
        fs_pollfds(&fds[FD_FS]);
        fds[FD_GALLERY] = (struct pollfd){gallery_fd(), POLLIN, 0};
        fds[FD_GREETD] = (struct pollfd){callia_greeter ? greetd_fd() : -1, POLLIN, 0};
        if (callia_greeter)
            greetd_watch_pollfds(&fds[FD_OPTIONS]);
        else
            fds[FD_OPTIONS] = fds[FD_OPTIONS_USER] = fds[FD_OPTIONS_LOCAL] = (struct pollfd){-1, 0, 0};
        /* Each script's commands and files, in component order. */
        size_t used = FD_FIXED;
        struct component *component, *next;
        wl_list_for_each(component, &callia.components, link) {
            if (!component->script)
                continue;
            component->fd_at = used;
            component->fd_count = 0;
            struct pollfd *slice = fds_reserve(used, 128);
            if (!slice)
                continue;
            component->fd_count = script_pollfds(component->script, slice, 128);
            used += component->fd_count;
        }
        fds = callia.fds;
        int ready = poll(fds, (nfds_t)used, loop_timeout());
        if (ready < 0 && errno != EINTR) {
            wl_display_cancel_read(callia.display);
            perror("callia: poll");
            status = 1;
            break;
        }
        if (ready > 0 && (fds[FD_DISPLAY].revents & POLLIN)) {
            if (wl_display_read_events(callia.display) < 0) {
                fprintf(stderr, "callia: lost the Wayland display\n");
                status = 1;
                break;
            }
        } else {
            wl_display_cancel_read(callia.display);
        }
        if (fds[FD_DISPLAY].revents & (POLLERR | POLLHUP)) {
            fprintf(stderr, "callia: the Wayland display closed\n");
            status = 1;
            break;
        }
        if (wl_display_dispatch_pending(callia.display) < 0) {
            fprintf(stderr, "callia: Wayland error: %s\n", strerror(wl_display_get_error(callia.display)));
            status = 1;
            break;
        }
        if (fds[FD_SIGNAL].revents & POLLIN)
            callia.running = false;

        /* What the scripts wait on, before the directory: a reload replaces
           a script, and with it the descriptors polled for it. */
        double now = now_seconds();
        wl_list_for_each(component, &callia.components, link) {
            if (!component->script)
                continue;
            script_events(component->script, fds + component->fd_at, component->fd_count, now);
            const char *message = script_take_error(component->script);
            if (message)
                set_error(component, message, true);
        }
        if (fds[FD_REPEAT].revents & POLLIN) {
            unsigned repeats = desk_repeat_fired(&callia.keyboard.repeat);
            for (unsigned i = 0; i < repeats && callia.keyboard.repeat.active; ++i)
                keyboard_key_down(callia.keyboard.repeat.key);
        }
        if (fds[FD_IPC].revents & POLLIN)
            ipc_dispatch();
        if (fds[FD_AUDIO].revents & POLLIN)
            audio_dispatch();
        battery_dispatch(fds[FD_BATTERY].revents & POLLIN, now);
        if (callia_greeter) {
            greetd_dispatch(fds[FD_GREETD].revents);
            gallery_dispatch(fds[FD_GALLERY].revents & POLLIN);
            greetd_deadline(); /* Past it, the theme's exit has played: go. */
            if (greetd_watch_dispatch(&fds[FD_OPTIONS]) && !greeter_fell_back) {
                struct component *main_lua = component_find("main.lua");
                if (main_lua)
                    component_load(main_lua); /* The options changed: the theme runs again. */
            }
        } else {
            audio_tick(now);
            status_dispatch(now);
            notifications_dispatch(now);
            media_dispatch(now);
            polkit_dispatch(now, fds[FD_POLKIT_HELPER].revents);
            wallpaper_dispatch(fds[FD_WALLPAPER].revents & POLLIN, now);
            calendar_dispatch(fds[FD_CALENDAR].revents & POLLIN, now);
            fs_dispatch(&fds[FD_FS], now);
            gallery_dispatch(fds[FD_GALLERY].revents & POLLIN);
        }
        if (fds[FD_INOTIFY].revents & POLLIN)
            directory_changed();
        if (fds[FD_PALETTE].revents && desk_watch_changed(&callia.palette_watch, fds[FD_PALETTE].revents))
            palette_changed();
        clock_tick();
        deliver_posted();
        wl_list_for_each_safe(component, next, &callia.components, link) {
            if (!component->script)
                continue;
            script_run_effects(component->script);
            const char *message = script_take_error(component->script);
            if (message)
                set_error(component, message, true);
            if (script_dirty(component->script))
                component_build(component);
        }
        if (callia_greeter)
            greeter_check();
        if (callia.errors_changed)
            errors_update();
        if (callia.errors_until > 0 && now_seconds() >= callia.errors_until)
            errors_hide();
        else if (ready == 0) {
            gallery_trim();
            render_trim();
        }
    }

    /* Quitting: `callia msg` and a callia started in its place (a restart)
       stop finding this one now, not once the rest is shut down (a
       thumbnail still being made holds that up for seconds). */
    if (!callia_app)
        ipc_stop();
    struct component *component, *next;
    wl_list_for_each_safe(component, next, &callia.components, link) component_remove(component);
    component_close_surfaces(&callia.errors);
    tree_free(&callia.errors.tree);
    anim_free(callia.errors.anims);
    struct output *output, *following;
    wl_list_for_each_safe(output, following, &callia.outputs, link) output_destroy(output);
    audio_stop();
    battery_stop();
    apps_stop();
    notifications_stop();
    media_stop();
    polkit_stop();
    wallpaper_stop();
    calendar_stop();
    fs_stop();
    share_stop();
    status_stop();
    capture_finish();
    compositor_finish();
    pointer_release();
    keyboard_release();
    desk_keyboard_close(&callia.keyboard.xkb);
    desk_repeat_close(&callia.keyboard.repeat);
    if (callia.cursor_manager)
        wp_cursor_shape_manager_v1_destroy(callia.cursor_manager);
    if (callia.seat)
        wl_seat_release(callia.seat);
    render_finish();
    if (callia.layer_shell)
        zwlr_layer_shell_v1_destroy(callia.layer_shell);
    desk_globals_finish(&callia.globals);
    wl_registry_destroy(callia.registry);
    wl_display_disconnect(callia.display);
    desk_watch_close(&callia.palette_watch);
    if (callia.inotify >= 0)
        close(callia.inotify);
    if (signal_fd >= 0)
        close(signal_fd);
    free(callia.fds);
    free(callia.palette_path);
    free(callia.directory);
    free(callia.lib_directory);
    free(callia.app_file);
    free(callia.app_directory);
    if (callia_greeter)
        greetd_finish();
    return status ? status : callia.status;
}

/* --snapshot: draw one component offscreen into a PNG, as it is once its
   animations have settled. */
static int snapshot(const char *path, const char *png, int width, int height, double scale)
{
    /* Empty, but services walk them when a component calls one (notifications.setup). */
    wl_list_init(&callia.outputs);
    wl_list_init(&callia.components);
    wl_list_init(&callia.errors.surfaces);
    callia.palette_path = desk_palette_path();
    theme_load();
    battery_start();
    char error[2048];
    if (!render_init(NULL, error, sizeof error)) {
        fprintf(stderr, "callia: %s\n", error);
        return 1;
    }
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    /* A file in apps/ is an app's: a Window, its screen the window's size. */
    if (slash && slash - path >= 4 && strncmp(slash - 4, "apps", 4) == 0 && (slash - path == 4 || slash[-5] == '/'))
        callia_app = true;
    fs_synchronous();
    size_t length;
    char reason[1024];
    KeepStore *keep = keep_new();
    Script *script = NULL;
    char *source = script_read(path, &length, reason, sizeof reason);
    if (!source)
        snprintf(error, sizeof error, "%s: %s", name, reason);
    else
        script = script_open(name, source, length, &callia.theme, keep, error, sizeof error);
    free(source);
    Tree tree = {0};
    BuildContext context = {.first = true, .covered = -1};
    if (callia_app && width > 0 && height > 0)
        context.screen_width = context.output_width = width, context.screen_height = context.output_height = height;
    if (!script || !script_build(script, &tree, &context, error, sizeof error)) {
        fprintf(stderr, "callia: %s\n", error);
        script_close(script);
        keep_free(keep);
        render_finish();
        free(callia.palette_path);
        return 1;
    }
    tree_layout(tree.root, 0, 0, scale);
    bool fill_w = (tree.layer.anchor & ANCHOR_LEFT) && (tree.layer.anchor & ANCHOR_RIGHT);
    float w = width > 0 ? (float)width : tree.root->width >= 0 ? tree.root->width : fill_w ? 1280 : tree.root->measured_w;
    float h = height > 0 ? (float)height : tree.root->height >= 0 ? tree.root->height : tree.root->measured_h;
    if (w < 1)
        w = 1;
    if (h < 1)
        h = 1;
    tree_layout(tree.root, w, h, scale);
    int pw = (int)lround(w * scale), ph = (int)lround(h * scale);
    unsigned char *pixels = render_offscreen(pw, ph, scale, tree.root);
    int status = 1;
    if (pixels) {
        png_image image = {.version = PNG_IMAGE_VERSION, .width = (png_uint_32)pw, .height = (png_uint_32)ph,
                           .format = PNG_FORMAT_RGBA};
        if (png_image_write_to_file(&image, png, 0, pixels, pw * 4, NULL)) {
            status = 0;
            fprintf(stderr, "callia: wrote %s (%d×%d)\n", png, pw, ph);
        } else {
            fprintf(stderr, "callia: %s: %s\n", png, image.message);
        }
        free(pixels);
    }
    tree_free(&tree);
    script_close(script);
    keep_free(keep);
    battery_stop();
    fs_stop();
    render_finish();
    free(callia.palette_path);
    return status;
}

#ifndef LOGIN_THEMES
#define LOGIN_THEMES "/usr/share/login/themes"
#endif

/* Pictures a built tree names that can't be read, each said once. */
static int missing_pictures(const Node *node, const char *state, char seen[][512], int *seen_count)
{
    if (!node)
        return 0;
    int missing = 0;
    if (node->image && strncmp(node->image, "memory:", 7) != 0 && access(node->image, R_OK) != 0) {
        bool said = false;
        for (int i = 0; i < *seen_count && !said; ++i)
            said = strcmp(seen[i], node->image) == 0;
        if (!said) {
            printf("  a picture it shows can't be read (%s): %s\n", state, node->image);
            if (*seen_count < 32)
                snprintf(seen[(*seen_count)++], 512, "%s", node->image);
            missing = 1;
        }
    }
    for (int i = 0; i < node->child_count; ++i)
        missing += missing_pictures(node->children[i], state, seen, seen_count);
    return missing;
}

/* callia greeter --check: the theme run offscreen once in each state the
   greeter table can be in, with made-up users, and what's wrong with it
   printed; with png, the usual screen drawn there (a preview). */
static int greeter_checkup(const char *directory, const char *png, int width, int height)
{
    wl_list_init(&callia.outputs);
    wl_list_init(&callia.components);
    wl_list_init(&callia.errors.surfaces);
    callia.directory = strdup(directory);
    callia_config_directory = callia.directory;
    if (asprintf(&callia.lib_directory, "%s/lib", directory) >= 0)
        callia_lib_directory = callia.lib_directory;
    theme_load();
    battery_start();
    char *named = greetd_start();
    free(named);
    char error[2048];
    const char *slash = strrchr(directory, '/');
    printf("%s\n", slash && slash[1] ? slash + 1 : directory);
    int problems = 0;
    if (!greetd_theme(directory, error, sizeof error)) {
        printf("  %s\n", error);
        greetd_finish();
        battery_stop();
        return 1;
    }
    printf("  api %d (this login's is %d)\n", greetd_theme_api(), LOGIN_API);
    problems += greetd_check_options();
    if (!render_init(NULL, error, sizeof error)) {
        fprintf(stderr, "callia: %s\n", error);
        greetd_finish();
        battery_stop();
        return 1;
    }
    if (png)
        greetd_check_pictures();
    char path[4200], reason[1024], seen[32][512];
    int seen_count = 0;
    snprintf(path, sizeof path, "%s/main.lua", directory);
    size_t length = 0;
    char *source = script_read(path, &length, reason, sizeof reason);
    if (!source) {
        printf("  main.lua: %s\n", reason);
        ++problems;
    }
    const char *state;
    for (int n = 0; source && (state = greetd_check_state(n)); ++n) {
        KeepStore *keep = keep_new();
        Script *script = script_open("main.lua", source, length, &callia.theme, keep, error, sizeof error);
        Tree tree = {0};
        BuildContext context = {.first = true, .covered = -1};
        if (!script || !script_build(script, &tree, &context, error, sizeof error)) {
            printf("  %s (%s)\n", error, state);
            ++problems;
        } else {
            problems += missing_pictures(tree.root, state, seen, &seen_count);
            if (n == 0 && png && greetd_images_pending()) {
                /* Its pictures, decoded on the gallery's worker, then the theme run
                   afresh with them there from the start: built again in the same
                   script, they'd be new, and caught at the start of their entrance. */
                double until = now_seconds() + 5;
                while (greetd_images_pending() && now_seconds() < until) {
                    struct pollfd ready = {gallery_fd(), POLLIN, 0};
                    if (poll(&ready, 1, 100) > 0)
                        gallery_dispatch(true);
                }
                tree_free(&tree);
                tree = (Tree){0};
                script_close(script);
                keep_free(keep);
                keep = keep_new();
                context = (BuildContext){.first = true};
                script = script_open("main.lua", source, length, &callia.theme, keep, error, sizeof error);
                if (!script || !script_build(script, &tree, &context, error, sizeof error)) {
                    printf("  %s (%s, with its pictures)\n", error, state);
                    ++problems;
                }
            }
            if (n == 0 && png && tree.root) {
                float w = width > 0 ? (float)width : 1280, h = height > 0 ? (float)height : 800;
                tree_layout(tree.root, w, h, 1);
                unsigned char *pixels = render_offscreen((int)w, (int)h, 1, tree.root);
                png_image image = {.version = PNG_IMAGE_VERSION, .width = (png_uint_32)w, .height = (png_uint_32)h,
                                   .format = PNG_FORMAT_RGBA};
                if (!pixels || !png_image_write_to_file(&image, png, 0, pixels, (int)w * 4, NULL)) {
                    printf("  can't write %s: %s\n", png, pixels ? image.message : "out of memory");
                    ++problems;
                } else {
                    printf("  drew the usual screen into %s\n", png);
                }
                free(pixels);
            }
        }
        tree_free(&tree);
        script_close(script);
        keep_free(keep);
    }
    free(source);
    if (problems)
        printf("  %d problem%s\n", problems, problems == 1 ? "" : "s");
    else
        printf("  no problems, in %d states\n", 7);
    if (png)
        gallery_stop();
    render_finish();
    greetd_finish();
    battery_stop();
    return problems ? 1 : 0;
}

/* A theme given by name is one of the installed ones; a folder, written as
   a path (a '/' in it, or from '.'), is itself. A bare name is never the
   folder of that name where callia was started: Settings, started in a
   checkout with a callia/ folder, drew that instead of the theme. */
static char *theme_directory(const char *theme)
{
    char *directory = NULL;
    if (strchr(theme, '/') || theme[0] == '.')
        directory = realpath(theme, NULL);
    else if (asprintf(&directory, "%s/%s", LOGIN_THEMES, theme) < 0)
        directory = NULL;
    return directory;
}

/* callia greeter: the theme's folder is the components' directory, its
   lib/ the modules'. A theme that can't be found or read, or needs a newer
   API, leaves the fallback to show why. */
static int greeter(const char *theme)
{
    char *named = greetd_start(), *directory = NULL, problem[1024] = "";
    const char *name = named && named[0] ? named : "callia";
    if (theme) {
        if (!(directory = theme_directory(theme)))
            snprintf(problem, sizeof problem, "%s: %s", theme, strerror(errno));
    } else if (strchr(name, '/') || name[0] == '.')
        snprintf(problem, sizeof problem, "login.conf: theme = %s isn't a theme's name", name);
    else if (asprintf(&directory, "%s/%s", LOGIN_THEMES, name) < 0)
        directory = NULL;
    free(named);
    if (!directory && !problem[0]) {
        fprintf(stderr, "callia: out of memory\n");
        return 1;
    }
    if (directory && !greetd_theme(directory, problem, sizeof problem))
        fprintf(stderr, "callia: %s\n", problem);
    if (problem[0] && callia_greeter_mode == GREETER_TEST) { /* Nothing to try: say why. */
        free(directory);
        greetd_finish();
        return 1;
    }
    if (problem[0])
        greeter_theme_problem = problem;
    int status = run(directory ? directory : "/", NULL);
    greeter_theme_problem = NULL;
    free(directory);
    return status;
}

static void usage(FILE *stream)
{
    fprintf(stream,
            "Usage: callia [-d DIRECTORY]\n"
            "       callia msg COMPONENT [WORD...]\n"
                    "       callia check FILE...\n"
            "       callia app NAME [-d DIRECTORY] [ARGUMENT...]\n"
            "       callia todo add [-l LIST] TEXT... | list [LIST] | done ID\n"
            "       callia greeter [--test | --check [-o PREVIEW.png]] [-t THEME]\n"
            "       callia --snapshot COMPONENT.lua OUT.png [-w WIDTH] [-H HEIGHT] [-s SCALE]\n"
            "       callia --defaults [COMPONENT [--print]] [-d DIRECTORY]\n"
            "\n"
            "Draw the desktop's panels from the Lua components in DIRECTORY\n"
            "(default ~/.config/callia), reloading each one when it's saved.\n"
            "\n"
            "  msg COMPONENT WORD... hand the words to the running callia's COMPONENT\n"
            "                        (its callia.on_message), as `callia msg launcher toggle`;\n"
            "                        with no words, succeed if COMPONENT is loaded\n"
            "  app NAME              run DIRECTORY/apps/NAME.lua, a Window, as an app of its own\n"
            "  todo add|list|done    tasks from a script or a key: add [-l LIST] TEXT (in plain\n"
            "                        words: buy milk tomorrow 17:00 #home !!), list [LIST], done ID\n"
                    "  check FILE...         warn where a component gets the design wrong by hand: a\n"
                    "                        colour written out, the old palette's roles\n"
            "  greeter               the login screen, under greetd (in livia --greeter): the\n"
            "                        theme login.conf names, sandboxed, with the greeter table\n"
            "  -t, --theme THEME     the greeter's theme, a folder or an installed one's name,\n"
            "                        in place of login.conf's\n"
            "      --test            the login screen in a window of the session, with made-up\n"
            "                        users, reloading as it's saved: \"fail\" fails, \"otp\" asks\n"
            "                        a second question, any other password pretends to log in\n"
            "      --check           run the theme offscreen in each state it can be in, and\n"
            "                        say what's wrong with it; -o draws its usual screen\n"
            "  -o, --output PNG      with --check, the preview to draw\n"
            "  -d, --directory DIR   load components from DIR\n"
            "      --defaults        how DIRECTORY's components stand against the shipped ones;\n"
            "                        with COMPONENT, how it differs (diff -u)\n"
            "  -p, --print           with --defaults COMPONENT, the shipped version itself\n"
            "      --snapshot        draw one component offscreen into a PNG and exit\n"
            "  -w, --width N         the snapshot's width (default the component's, or 1280)\n"
            "  -H, --height N        the snapshot's height (default the component's)\n"
            "  -s, --scale S         the snapshot's scale (default 1)\n"
            "  -h, --help            show this help\n"
            "  -v, --version         show the version\n");
}

/* callia check FILE...: what in a component gets the design wrong by hand,
   as warnings with their lines: a colour written out ("#d93a3f"), and the
   old palette's roles (theme.accent) where Material's are meant. 0 when
   there's nothing, 1 when there is, 2 when a file can't be read. */
static int check_files(int count, char **paths)
{
    static const char *const old_roles[] = {"background", "foreground", "accent", "highlight", "muted",
                                            "selection_background", "selection_foreground", "border_active",
                                            "border_inactive", "urgent"};
    int status = 0;
    for (int f = 0; f < count; ++f) {
        FILE *file = fopen(paths[f], "r");
        if (!file) {
            fprintf(stderr, "callia: %s: %s\n", paths[f], strerror(errno));
            status = 2;
            continue;
        }
        char line[4096];
        int number = 0, found = 0;
        bool long_comment = false;
        while (fgets(line, sizeof line, file)) {
            ++number;
            if (long_comment) {
                if (strstr(line, "]]"))
                    long_comment = false;
                continue;
            }
            /* The code before a comment: "--" outside a string. */
            char quote = 0;
            for (char *c = line; *c; ++c) {
                if (quote) {
                    if (*c == '\\' && c[1])
                        ++c;
                    else if (*c == quote)
                        quote = 0;
                } else if (*c == '"' || *c == '\'') {
                    quote = *c;
                } else if (c[0] == '-' && c[1] == '-') {
                    if (c[2] == '[' && c[3] == '[' && !strstr(c, "]]"))
                        long_comment = true;
                    /* "-- check: data": the line's colours are values (a
                       setting's default), not drawn. */
                    if (strstr(c, "check: data"))
                        line[0] = 0;
                    *c = 0;
                    break;
                }
            }
            for (const char *c = line; (c = strchr(c, '#'));) {
                size_t digits = strspn(c + 1, "0123456789abcdefABCDEF");
                bool quoted = c > line && (c[-1] == '"' || c[-1] == '\'');
                if (quoted && (digits == 3 || digits == 6 || digits == 8) && (c[1 + digits] == '"' || c[1 + digits] == '\'')) {
                    printf("%s:%d: the colour %.*s written out: use style's roles (style.primary, style.on_surface, "
                           "style.container, ...) so it follows the wallpaper and the mode\n",
                           paths[f], number, (int)digits + 1, c);
                    ++found;
                }
                c += 1 + digits;
            }
            /* A spring or a timed ease written in a component: the style's
               tokens (style.quick, style.slide, style.soft, style.fade)
               follow the Animation page's speed and springiness. A linear
               ease (a spinner) and one timed by a variable are left. */
            if (!strstr(paths[f], "lib/")) {
                const char *spring_at = strstr(line, "spring {");
                if (!spring_at)
                    spring_at = strstr(line, "spring{");
                const char *ease_at = strstr(line, "ease {");
                if (!ease_at)
                    ease_at = strstr(line, "ease{");
                bool timed = false;
                if (ease_at && !strstr(ease_at, "linear")) {
                    const char *d = strstr(ease_at, "duration");
                    if (d) {
                        d += strcspn(d, "=");
                        d += *d == '=';
                        d += strspn(d, " ");
                        timed = isdigit((unsigned char)*d) || *d == '.';
                    }
                }
                if (spring_at || timed) {
                    printf("%s:%d: a %s written out: use style's motion (style.quick, style.slide, style.soft, "
                           "style.fade) or ui.motion, so the Animation page's speed and springiness reach it\n",
                           paths[f], number, spring_at ? "spring" : "timed ease");
                    ++found;
                }
            }
            for (const char *c = line; (c = strstr(c, "theme."));) {
                bool word_start = c == line || !(isalnum((unsigned char)c[-1]) || c[-1] == '_');
                const char *name = c + 6;
                size_t n = strspn(name, "abcdefghijklmnopqrstuvwxyz_");
                for (size_t r = 0; word_start && r < sizeof old_roles / sizeof *old_roles; ++r) {
                    if (strlen(old_roles[r]) == n && strncmp(name, old_roles[r], n) == 0) {
                        printf("%s:%d: theme.%s is the old palette's: style's Material roles follow the mode "
                               "(style.on_surface, style.primary, style.outline, style.danger, ...)\n",
                               paths[f], number, old_roles[r]);
                        ++found;
                    }
                }
                c = name + n;
            }
        }
        fclose(file);
        if (found && status == 0)
            status = 1;
    }
    return status;
}

int main(int argc, char **argv)
{
    callia_argv = argv;
    if (getenv("CALLIA_TIMING"))
        timing_from = now_seconds();
    if (argc >= 2 && strcmp(argv[1], "check") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: callia check FILE...\n");
            return 2;
        }
        return check_files(argc - 2, argv + 2);
    }
    if (argc >= 2 && strcmp(argv[1], "todo") == 0)
        return calendar_command(argc - 2, argv + 2);
    if (argc >= 2 && strcmp(argv[1], "msg") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: callia msg COMPONENT [WORD...]\n");
            return 2;
        }
        return ipc_send(argc - 2, argv + 2);
    }
    const char *app = NULL;
    if (argc >= 2 && strcmp(argv[1], "app") == 0) {
        if (argc < 3 || !argv[2][0] || strchr(argv[2], '/') || argv[2][0] == '.') {
            fprintf(stderr, "Usage: callia app NAME [-d DIRECTORY] [ARGUMENT...]\n");
            return 2;
        }
        app = argv[2];
        argc -= 2, argv += 2; /* The options after NAME. */
    } else if (argc >= 2 && strcmp(argv[1], "greeter") == 0) {
        callia_greeter = true;
        argc -= 1, argv += 1;
    }
    static const struct option options[] = {
        {"directory", required_argument, NULL, 'd'},
        {"theme", required_argument, NULL, 't'},
        {"snapshot", no_argument, NULL, 'S'},
        {"defaults", no_argument, NULL, 'D'},
        {"print", no_argument, NULL, 'p'},
        {"test", no_argument, NULL, 'T'},
        {"check", no_argument, NULL, 'C'},
        {"output", required_argument, NULL, 'o'},
        {"width", required_argument, NULL, 'w'},
        {"height", required_argument, NULL, 'H'},
        {"scale", required_argument, NULL, 's'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, 'v'},
        {NULL, 0, NULL, 0},
    };
    const char *directory = NULL, *theme = NULL, *output = NULL;
    bool snap = false, defaults = false, print = false;
    int width = 0, height = 0;
    double scale = 1;
    int option;
    while ((option = getopt_long(argc, argv, "d:t:o:w:H:s:phv", options, NULL)) != -1) {
        char *end;
        switch (option) {
        case 'd':
            directory = optarg;
            break;
        case 't':
            theme = optarg;
            break;
        case 'S':
            snap = true;
            break;
        case 'D':
            defaults = true;
            break;
        case 'p':
            print = true;
            break;
        case 'T':
        case 'C':
            if (!callia_greeter) {
                fprintf(stderr, "callia: --%s is the greeter's: callia greeter --%s\n", option == 'T' ? "test" : "check",
                        option == 'T' ? "test" : "check");
                return 2;
            }
            callia_greeter_mode = option == 'T' ? GREETER_TEST : GREETER_CHECK;
            break;
        case 'o':
            output = optarg;
            break;
        case 'w':
        case 'H': {
            long value = strtol(optarg, &end, 10);
            if (*end || value < 1 || value > 16384) {
                fprintf(stderr, "callia: %s isn't a size from 1 to 16384\n", optarg);
                return 2;
            }
            *(option == 'w' ? &width : &height) = (int)value;
            break;
        }
        case 's':
            scale = strtod(optarg, &end);
            if (*end || !(scale >= 0.25 && scale <= 8)) {
                fprintf(stderr, "callia: %s isn't a scale from 0.25 to 8\n", optarg);
                return 2;
            }
            break;
        case 'h':
            usage(stdout);
            return 0;
        case 'v':
            puts("callia " CALLIA_VERSION);
            return 0;
        default:
            usage(stderr);
            return 2;
        }
    }
    if (defaults || print) {
        if (!defaults || callia_greeter || app || snap || argc - optind > 1 || (print && argc - optind != 1)) {
            usage(stderr);
            return 2;
        }
        char *home = directory ? NULL : components_directory();
        if (!directory && !home) {
            fprintf(stderr, "callia: neither XDG_CONFIG_HOME nor HOME is set\n");
            return 2;
        }
        int status = defaults_report(directory ? directory : home, optind < argc ? argv[optind] : NULL, print);
        free(home);
        return status;
    }
    if (snap) {
        if (argc - optind != 2) {
            usage(stderr);
            return 2;
        }
        if (directory) { /* -d: the component sees that directory as its own (an app's callia.conf). */
            callia.directory = strdup(directory);
            callia_config_directory = callia.directory;
        }
        return snapshot(argv[optind], argv[optind + 1], width, height, scale);
    }
    if (app) { /* An app's own arguments: callia.args. */
        callia_app_args = argv + optind;
        callia_app_arg_count = argc - optind;
        optind = argc;
    }
    if (optind != argc || (theme && !callia_greeter) || (callia_greeter && (directory || snap))) {
        usage(stderr);
        return 2;
    }
    if (output && callia_greeter_mode != GREETER_CHECK) {
        usage(stderr);
        return 2;
    }
    if (callia_greeter && callia_greeter_mode == GREETER_CHECK) {
        char *checked = theme_directory(theme ? theme : "callia");
        if (!checked) {
            fprintf(stderr, "callia: %s: %s\n", theme ? theme : "callia", strerror(errno));
            return 1;
        }
        int status = greeter_checkup(checked, output, width, height);
        free(checked);
        return status;
    }
    if (callia_greeter)
        return greeter(theme);
    char *default_directory = NULL;
    if (!directory) {
        default_directory = components_directory();
        if (!default_directory) {
            fprintf(stderr, "callia: neither XDG_CONFIG_HOME nor HOME is set\n");
            return 1;
        }
        write_defaults(default_directory);
        directory = default_directory;
    }
    int status = run(directory, app);
    free(default_directory);
    return status;
}
