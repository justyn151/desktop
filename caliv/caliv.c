#define _GNU_SOURCE
#include "caliv.h"

#include <dirent.h>
#include <errno.h>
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
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>

#include "desk.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

/* How long the error panel stays, and how long it takes to fade at the end. */
#define ERRORS_SECONDS 5.0
#define ERRORS_FADE 0.25

/* The component written on the first start, from shell/bar.lua. */
static const unsigned char default_bar[] = {
#include "default-bar.h"
};

struct output {
    struct wl_list link;
    struct wl_output *wl_output;
    uint32_t global;
    char *name;
    bool ready; /* Its first done event has come: surfaces may go on it. */
};

struct component;

struct surface {
    struct wl_list link;
    struct component *component;
    struct output *output; /* NULL: the compositor's choice. */
    DeskWindow window;
    RenderTarget *target;
    int width, height, exclusive; /* What was asked of the compositor. */
    bool closed;
};

struct component {
    struct wl_list link;
    char *name; /* "bar.lua"; "" for the error panel. */
    char *path;
    Script *script;     /* NULL until the file first runs; the error panel has none. */
    KeepStore *keep;    /* caliv.keep's values, across reloads. */
    AnimStore *anims;
    Tree tree;          /* The last build that worked; root NULL when none has. */
    char *error;        /* What's wrong now, or NULL. */
    bool runtime_error; /* error came from a callback, not from loading or building. */
    char *last_error;   /* The last error shown, so the same one doesn't pop up again. */
    bool closing;       /* Its exit animation has finished: close the surfaces. */
    size_t fd_at, fd_count; /* Its script's slice of the loop's pollfds. */
    struct wl_list surfaces;
};

static struct {
    struct wl_display *display;
    struct wl_registry *registry;
    DeskGlobals globals;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wl_list outputs;
    struct wl_list components;
    struct component errors; /* The panel listing failed components. */
    double errors_until;     /* When it goes; 0 while it isn't shown. */
    bool errors_new;         /* Something new failed since the panel was last built. */
    bool errors_changed;     /* The list of errors changed: build the panel again. */
    Node *errors_track, *errors_left; /* Its countdown: the track, and what's left of it. */

    char *directory;
    int inotify;
    char *palette_path;
    DeskWatch palette_watch;
    Theme theme;
    time_t second; /* The wall clock's second and minute at the last tick. */
    long minute;
    struct pollfd *fds;
    size_t fd_capacity;
    bool running;
} caliv;

static const DeskPalette fallback_palette = {{
    0x1e1e2e, 0xcdd6f4, 0x89b4fa, 0xf9e2af, 0x6c7086, 0x45475a, 0xcdd6f4, 0x89b4fa, 0x313244, 0xf38ba8,
}};

static void theme_load(void)
{
    DeskPalette palette = fallback_palette;
    if (caliv.palette_path && desk_palette_load(caliv.palette_path, &palette) != 0)
        palette = fallback_palette;
    caliv.theme.count = DESK_ROLE_COUNT;
    for (int i = 0; i < DESK_ROLE_COUNT; ++i) {
        caliv.theme.rgb[i] = palette.rgb[i];
        caliv.theme.names[i] = desk_role_name((enum desk_role)i);
    }
    caliv.theme.font = "monospace";
    caliv.theme.font_size = 14;
    caliv.theme.icon_font = "Symbols Nerd Font Mono";
}

static Color role_color(int role)
{
    uint32_t rgb = caliv.theme.rgb[role];
    return (Color){(rgb >> 16 & 0xff) / 255.0f, (rgb >> 8 & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1};
}

/* caliv.conf, beside the components: [animation] speed and enabled. */
struct config {
    double speed;
    bool enabled;
};

static void config_line(void *data, const char *section, const char *key, const char *value, int line)
{
    struct config *config = data;
    if (!key) {
        fprintf(stderr, "caliv: caliv.conf:%d: not a key = value line\n", line);
        return;
    }
    if (strcmp(section, "animation") == 0 && strcmp(key, "speed") == 0) {
        char *end;
        double speed = strtod(value, &end);
        if (*end || !(speed >= 0.05 && speed <= 20))
            fprintf(stderr, "caliv: caliv.conf:%d: speed is a number from 0.05 to 20\n", line);
        else
            config->speed = speed;
    } else if (strcmp(section, "animation") == 0 && strcmp(key, "enabled") == 0) {
        if (!desk_parse_bool(value, &config->enabled))
            fprintf(stderr, "caliv: caliv.conf:%d: enabled is true or false\n", line);
    } else {
        fprintf(stderr, "caliv: caliv.conf:%d: unknown setting [%s] %s\n", line, section, key);
    }
}

static void config_load(void)
{
    struct config config = {1, true};
    char *path = NULL;
    if (asprintf(&path, "%s/caliv.conf", caliv.directory) >= 0) {
        int error = desk_ini_load(path, config_line, &config);
        if (error && error != ENOENT)
            fprintf(stderr, "caliv: %s: %s\n", path, strerror(error));
        free(path);
    }
    anim_settings(config.speed, config.enabled);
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

static void surface_draw(void *data, DeskWindow *window)
{
    struct surface *surface = data;
    struct component *component = surface->component;
    Node *root = component->tree.root;
    if (!root)
        return;
    double scale = desk_window_scale(window);
    int width, height;
    desk_window_buffer_size(window, &width, &height);
    if (!surface->target) {
        char error[256];
        surface->target = render_target_open(window->surface, width, height, error, sizeof error);
        if (!surface->target) {
            fprintf(stderr, "caliv: %s: %s\n", component->name, error);
            return;
        }
    }
    double now = now_seconds();
    bool moving = component->anims && anim_apply(component->anims, root, now, scale);
    tree_layout(root, (float)window->width, (float)window->height, scale);
    /* The error panel counts down: the bar shrinks, then the panel fades. */
    if (component == &caliv.errors && caliv.errors_left) {
        double left = caliv.errors_until - now;
        double fraction = left <= 0 ? 0 : left / ERRORS_SECONDS;
        caliv.errors_left->w = (float)(caliv.errors_track->w * fraction);
        root->opacity *= (float)(left >= ERRORS_FADE ? 1 : left <= 0 ? 0 : left / ERRORS_FADE);
        moving |= left > 0;
    }
    render_draw(surface->target, width, height, scale, root, component->error != NULL, role_color(DESK_URGENT));
    desk_window_present(window);
    if (!render_swap(surface->target))
        fprintf(stderr, "caliv: %s: can't show a frame\n", component->name);
    if (component->anims && anim_exit_done(component->anims))
        component->closing = true; /* It has left: close it from the loop. */
    else if (moving)
        window->dirty = true; /* Draw again on the next frame callback. */
}

static void surface_closed(void *data, DeskWindow *window)
{
    (void)window;
    struct surface *surface = data;
    surface->closed = true;
}

static const DeskWindowListener surface_listener = {.draw = surface_draw, .close = surface_closed};

static void surface_destroy(struct surface *surface)
{
    render_target_close(surface->target);
    desk_window_close(&surface->window);
    wl_list_remove(&surface->link);
    free(surface);
}

static void surface_create(struct component *component, struct output *output)
{
    const Tree *tree = &component->tree;
    struct surface *surface = calloc(1, sizeof *surface);
    if (!surface)
        return;
    surface->component = component;
    surface->output = output;
    surface_request(tree, &surface->width, &surface->height, &surface->exclusive);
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
        .keyboard = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE,
    };
    if (!desk_layer_open(&surface->window, &caliv.globals, caliv.layer_shell, output ? output->wl_output : NULL,
                         tree->layer.name_space, &config, &surface_listener, surface)) {
        free(surface);
        return;
    }
    wl_list_insert(component->surfaces.prev, &surface->link);
}

static void component_close_surfaces(struct component *component)
{
    struct surface *surface, *next;
    wl_list_for_each_safe(surface, next, &component->surfaces, link)
        surface_destroy(surface);
    component->closing = false;
}

static void component_redraw(struct component *component)
{
    struct surface *surface;
    wl_list_for_each(surface, &component->surfaces, link) desk_window_redraw(&surface->window);
}

/* Give the component a surface on each output its Layer asks for. When it
   had none, it's appearing: everything plays its enter. */
static void component_open_surfaces(struct component *component)
{
    if (!component->tree.root || !component->tree.layer.visible || !caliv.layer_shell)
        return;
    bool had = !wl_list_empty(&component->surfaces);
    const char *want = component->tree.layer.output;
    if (strcmp(want, "focused") == 0) {
        if (!had)
            surface_create(component, NULL);
    } else {
        struct output *output;
        wl_list_for_each(output, &caliv.outputs, link) {
            if (!output->ready || (strcmp(want, "all") != 0 && (!output->name || strcmp(want, output->name) != 0)))
                continue;
            bool has = false;
            struct surface *surface;
            wl_list_for_each(surface, &component->surfaces, link) has |= surface->output == output;
            if (!has)
                surface_create(component, output);
        }
    }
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
   only the size or the content changed, else make them again. */
static void component_apply(struct component *component, Tree *old)
{
    const LayerConfig *a = &component->tree.layer;
    if (!a->visible) {
        if (wl_list_empty(&component->surfaces))
            return;
        bool leaving = component->anims && (anim_exiting(component->anims) || anim_exit(component->anims, now_seconds()));
        if (leaving)
            component_redraw(component); /* The exit plays; the last frame closes it. */
        else
            component_close_surfaces(component);
        return;
    }
    if (component->anims && anim_exiting(component->anims)) {
        /* Shown again while leaving: back from wherever it got to. */
        anim_cancel_exit(component->anims);
        anim_reconcile(component->anims, component->tree.root, now_seconds());
        component->closing = false;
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
    struct surface *surface;
    wl_list_for_each(surface, &component->surfaces, link) {
        int width, height, exclusive;
        surface_request(&component->tree, &width, &height, &exclusive);
        if (width != surface->width || height != surface->height) {
            desk_layer_set_size(&surface->window, width, height);
            surface->width = width, surface->height = height;
        }
        if (exclusive != surface->exclusive) {
            zwlr_layer_surface_v1_set_exclusive_zone(surface->window.layer, exclusive);
            surface->exclusive = exclusive;
        }
        desk_window_redraw(&surface->window);
    }
}

/* Errors */

static void set_error(struct component *component, const char *message, bool runtime)
{
    if (!component->last_error || strcmp(component->last_error, message) != 0) {
        if (!runtime) /* script.c printed a callback's already. */
            fprintf(stderr, "caliv: %s\n", message);
        free(component->last_error);
        component->last_error = strdup(message);
        caliv.errors_new = true;
    }
    if (!component->error || strcmp(component->error, message) != 0) {
        free(component->error);
        component->error = strdup(message);
        caliv.errors_changed = true;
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
    caliv.errors_changed = true;
    component_redraw(component);
}

static void errors_hide(void)
{
    Tree old = caliv.errors.tree;
    caliv.errors.tree = (Tree){0};
    caliv.errors_track = caliv.errors_left = NULL;
    caliv.errors_until = 0;
    component_close_surfaces(&caliv.errors);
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
    struct component *errors = &caliv.errors;
    caliv.errors_changed = false;
    int count = 0;
    struct component *component;
    wl_list_for_each(component, &caliv.components, link) count += component->error != NULL;
    if (count == 0 || (!caliv.errors_new && caliv.errors_until == 0)) {
        /* Nothing is wrong, or nothing new while the panel is gone. */
        caliv.errors_new = false;
        errors_hide();
        return;
    }
    int lines = 0;
    wl_list_for_each(component, &caliv.components, link) {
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
    root->background = role_color(DESK_BACKGROUND);
    root->border = 2;
    root->border_color = role_color(DESK_URGENT);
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
    wl_list_for_each(component, &caliv.components, link) {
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
        title->color = role_color(DESK_URGENT);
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
            line->color = role_color(DESK_FOREGROUND);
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
    track->background = role_color(DESK_MUTED);
    track->background.a = 0.35f;
    left->background = role_color(DESK_URGENT);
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
        .name_space = "caliv-errors",
        .visible = true,
    };
    Tree old = errors->tree;
    errors->tree = tree;
    caliv.errors_track = track;
    caliv.errors_left = left;
    if (caliv.errors_new || caliv.errors_until == 0)
        caliv.errors_until = now_seconds() + ERRORS_SECONDS;
    caliv.errors_new = false;
    if (!wl_list_empty(&errors->surfaces))
        anim_reconcile(errors->anims, root, now_seconds());
    component_apply(errors, &old);
    tree_free(&old);
}

/* Components */

static struct component *component_find(const char *name)
{
    struct component *component;
    wl_list_for_each(component, &caliv.components, link) {
        if (strcmp(component->name, name) == 0)
            return component;
    }
    return NULL;
}

/* Run its bindings again and show what they make. A binding that fails
   leaves the last tree up, outlined. */
static void component_build(struct component *component)
{
    Tree tree;
    char error[2048];
    if (!script_build(component->script, &tree, error, sizeof error)) {
        set_error(component, error, false);
        return;
    }
    if (!component->runtime_error)
        clear_error(component);
    Tree old = component->tree;
    component->tree = tree;
    anim_reconcile(component->anims, tree.root, now_seconds());
    component_apply(component, &old);
    tree_free(&old);
}

/* Run the file from the start. When it fails, the script and tree that
   worked last stay. */
static void component_load(struct component *component)
{
    char error[2048], reason[1024];
    size_t length = 0;
    char *source = script_read(component->path, &length, reason, sizeof reason);
    Script *script = NULL;
    if (!source)
        snprintf(error, sizeof error, "%s: %s", component->name, reason);
    else
        script = script_open(component->name, source, length, &caliv.theme, component->keep, error, sizeof error);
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
        component->anims = anim_new();
        if (asprintf(&component->path, "%s/%s", caliv.directory, name) < 0 || !component->keep ||
            !component->anims || !(component->name = strdup(name))) {
            keep_free(component->keep);
            anim_free(component->anims);
            free(component);
            return;
        }
        wl_list_init(&component->surfaces);
        wl_list_insert(caliv.components.prev, &component->link);
    }
    component_load(component);
}

static void component_remove(struct component *component)
{
    component_close_surfaces(component);
    script_close(component->script);
    tree_free(&component->tree);
    keep_free(component->keep);
    anim_free(component->anims);
    wl_list_remove(&component->link);
    if (component->error)
        caliv.errors_changed = true;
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

/* Load every component in the directory, in name order. */
static void components_scan(void)
{
    DIR *dir = opendir(caliv.directory);
    if (!dir) {
        fprintf(stderr, "caliv: %s: %s\n", caliv.directory, strerror(errno));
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
        ssize_t length = read(caliv.inotify, buffer, sizeof buffer);
        if (length <= 0)
            break;
        for (char *p = buffer; p < buffer + length;) {
            struct inotify_event *event = (struct inotify_event *)p;
            p += sizeof *event + event->len;
            if (event->mask & IN_IGNORED) {
                fprintf(stderr, "caliv: %s went away; restart caliv once it's back\n", caliv.directory);
                continue;
            }
            if (!event->len)
                continue;
            if (strcmp(event->name, "caliv.conf") == 0) {
                fprintf(stderr, "caliv: reloading caliv.conf\n");
                config_load();
                continue;
            }
            if (!is_component(event->name))
                continue;
            if (event->mask & (IN_DELETE | IN_MOVED_FROM)) {
                struct component *component = component_find(event->name);
                if (component) {
                    fprintf(stderr, "caliv: %s removed\n", event->name);
                    component_remove(component);
                }
            } else {
                fprintf(stderr, "caliv: reloading %s\n", event->name);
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
    struct component *component, *next;
    wl_list_for_each_safe(component, next, &caliv.components, link) {
        if (!component->script)
            continue;
        if (script_watches(component->script) & WATCH_THEME_TOP)
            component_load(component);
        else
            script_touch(component->script, WATCH_THEME);
    }
    if (caliv.errors.tree.root)
        caliv.errors_changed = true;
}

/* The wall clock: bindings that show the second or the minute build again
   when it turns. */
static void clock_tick(void)
{
    time_t now = time(NULL);
    long minute = (long)(now / 60);
    unsigned what = (now != caliv.second ? WATCH_SECOND : 0) | (minute != caliv.minute ? WATCH_MINUTE : 0);
    caliv.second = now;
    caliv.minute = minute;
    if (!what)
        return;
    struct component *component;
    wl_list_for_each(component, &caliv.components, link) {
        if (component->script)
            script_touch(component->script, what);
    }
}

/* Milliseconds until the clock next turns for some binding, or -1. */
static int clock_timeout(void)
{
    unsigned watches = 0;
    struct component *component;
    wl_list_for_each(component, &caliv.components, link) {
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
    wl_list_for_each(component, &caliv.components, link) component_open_surfaces(component);
}

static void output_scale(void *data, struct wl_output *wl_output, int32_t factor)
{
    (void)data, (void)wl_output, (void)factor;
}

static void output_name(void *data, struct wl_output *wl_output, const char *name)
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

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
    .name = output_name,
    .description = output_description,
};

static void output_destroy(struct output *output)
{
    struct component *component;
    wl_list_for_each(component, &caliv.components, link) {
        struct surface *surface, *next;
        wl_list_for_each_safe(surface, next, &component->surfaces, link) {
            if (surface->output == output)
                surface_destroy(surface);
        }
    }
    if (wl_output_get_version(output->wl_output) >= WL_OUTPUT_RELEASE_SINCE_VERSION)
        wl_output_release(output->wl_output);
    else
        wl_output_destroy(output->wl_output);
    wl_list_remove(&output->link);
    free(output->name);
    free(output);
}

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                            uint32_t version)
{
    (void)data;
    if (desk_globals_bind(&caliv.globals, registry, name, interface, version))
        return;
    if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0 && !caliv.layer_shell) {
        caliv.layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        struct output *output = calloc(1, sizeof *output);
        if (!output)
            return;
        output->global = name;
        output->wl_output = wl_registry_bind(registry, name, &wl_output_interface, version < 4 ? version : 4);
        wl_output_add_listener(output->wl_output, &output_listener, output);
        wl_list_insert(caliv.outputs.prev, &output->link);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data, (void)registry;
    struct output *output;
    wl_list_for_each(output, &caliv.outputs, link) {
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
        return asprintf(&path, "%s/caliv", config) < 0 ? NULL : path;
    if (home && home[0])
        return asprintf(&path, "%s/.config/caliv", home) < 0 ? NULL : path;
    return NULL;
}

/* On the first start, the directory gets the shipped bar. */
static void write_defaults(const char *directory)
{
    struct stat st;
    if (stat(directory, &st) == 0)
        return;
    char *path = NULL;
    if (asprintf(&path, "%s/bar.lua", directory) < 0)
        return;
    int error = desk_write_default(path, default_bar, sizeof default_bar);
    if (error == 0)
        fprintf(stderr, "caliv: wrote %s\n", path);
    else if (error != EEXIST)
        fprintf(stderr, "caliv: can't write %s: %s\n", path, strerror(error));
    free(path);
}

static void component_surfaces_update(struct component *component)
{
    struct surface *surface, *following;
    wl_list_for_each_safe(surface, following, &component->surfaces, link) {
        if (surface->closed)
            surface_destroy(surface);
        else
            desk_window_update(&surface->window);
    }
    /* The exit's last frame was just drawn. */
    if (component->closing)
        component_close_surfaces(component);
}

static void surfaces_update(void)
{
    struct component *component, *next;
    wl_list_for_each_safe(component, next, &caliv.components, link) component_surfaces_update(component);
    component_surfaces_update(&caliv.errors);
}

/* Make room for count more pollfds after used. */
static struct pollfd *fds_reserve(size_t used, size_t count)
{
    if (used + count > caliv.fd_capacity) {
        size_t capacity = (used + count) * 2;
        struct pollfd *grown = realloc(caliv.fds, capacity * sizeof *grown);
        if (!grown)
            return NULL;
        caliv.fds = grown;
        caliv.fd_capacity = capacity;
    }
    return caliv.fds + used;
}

/* The poll timeout in milliseconds: the soonest of the error panel's end,
   the clock's next turn and every script's next timer. */
static int loop_timeout(void)
{
    double now = now_seconds(), soonest = -1;
    if (caliv.errors_until > 0)
        soonest = caliv.errors_until;
    struct component *component;
    wl_list_for_each(component, &caliv.components, link) {
        double deadline = component->script ? script_deadline(component->script) : -1;
        if (deadline >= 0 && (soonest < 0 || deadline < soonest))
            soonest = deadline;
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

static int run(const char *directory)
{
    caliv.directory = strdup(directory);
    wl_list_init(&caliv.outputs);
    wl_list_init(&caliv.components);
    wl_list_init(&caliv.errors.surfaces);
    caliv.errors.name = "";
    caliv.errors.anims = anim_new();
    caliv.palette_path = desk_palette_path();
    theme_load();
    config_load();
    caliv.second = time(NULL);
    caliv.minute = (long)(caliv.second / 60);

    caliv.display = wl_display_connect(NULL);
    if (!caliv.display) {
        fprintf(stderr, "caliv: can't connect to the Wayland display\n");
        return 1;
    }
    caliv.registry = wl_display_get_registry(caliv.display);
    wl_registry_add_listener(caliv.registry, &registry_listener, NULL);
    wl_display_roundtrip(caliv.display);
    const char *missing = desk_globals_missing(&caliv.globals);
    if (missing || !caliv.layer_shell) {
        fprintf(stderr, "caliv: the compositor has no %s\n", missing ? missing : "wlr-layer-shell");
        return 1;
    }
    char error[256];
    if (!render_init(caliv.display, error, sizeof error)) {
        fprintf(stderr, "caliv: %s\n", error);
        return 1;
    }

    caliv.inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (caliv.inotify < 0 ||
        inotify_add_watch(caliv.inotify, caliv.directory,
                          IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE | IN_DELETE_SELF) < 0)
        fprintf(stderr, "caliv: can't watch %s, so saving won't reload: %s\n", caliv.directory, strerror(errno));
    caliv.palette_watch.fd = -1;
    if (caliv.palette_path)
        desk_watch_open(&caliv.palette_watch, caliv.palette_path);

    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigprocmask(SIG_BLOCK, &signals, NULL);
    int signal_fd = signalfd(-1, &signals, SFD_NONBLOCK | SFD_CLOEXEC);
    signal(SIGPIPE, SIG_IGN);

    components_scan();
    errors_update();
    wl_display_roundtrip(caliv.display); /* Outputs' names and done events. */

    enum { FD_DISPLAY, FD_INOTIFY, FD_PALETTE, FD_SIGNAL, FD_FIXED };
    caliv.running = true;
    int status = 0;
    while (caliv.running) {
        surfaces_update();
        while (wl_display_prepare_read(caliv.display) != 0)
            wl_display_dispatch_pending(caliv.display);
        if (wl_display_flush(caliv.display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(caliv.display);
            fprintf(stderr, "caliv: lost the Wayland display\n");
            status = 1;
            break;
        }
        struct pollfd *fds = fds_reserve(0, FD_FIXED);
        if (!fds) {
            wl_display_cancel_read(caliv.display);
            status = 1;
            break;
        }
        fds[FD_DISPLAY] = (struct pollfd){wl_display_get_fd(caliv.display), POLLIN, 0};
        fds[FD_INOTIFY] = (struct pollfd){caliv.inotify, POLLIN, 0};
        fds[FD_PALETTE] = (struct pollfd){caliv.palette_watch.fd, POLLIN, 0};
        fds[FD_SIGNAL] = (struct pollfd){signal_fd, POLLIN, 0};
        /* Each script's commands and files, in component order. */
        size_t used = FD_FIXED;
        struct component *component, *next;
        wl_list_for_each(component, &caliv.components, link) {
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
        fds = caliv.fds;
        int ready = poll(fds, (nfds_t)used, loop_timeout());
        if (ready < 0 && errno != EINTR) {
            wl_display_cancel_read(caliv.display);
            perror("caliv: poll");
            status = 1;
            break;
        }
        if (ready > 0 && (fds[FD_DISPLAY].revents & POLLIN)) {
            if (wl_display_read_events(caliv.display) < 0) {
                fprintf(stderr, "caliv: lost the Wayland display\n");
                status = 1;
                break;
            }
        } else {
            wl_display_cancel_read(caliv.display);
        }
        if (fds[FD_DISPLAY].revents & (POLLERR | POLLHUP)) {
            fprintf(stderr, "caliv: the Wayland display closed\n");
            status = 1;
            break;
        }
        if (wl_display_dispatch_pending(caliv.display) < 0) {
            fprintf(stderr, "caliv: Wayland error: %s\n", strerror(wl_display_get_error(caliv.display)));
            status = 1;
            break;
        }
        if (fds[FD_SIGNAL].revents & POLLIN)
            caliv.running = false;

        /* What the scripts wait on, before the directory: a reload replaces
           a script, and with it the descriptors polled for it. */
        double now = now_seconds();
        wl_list_for_each(component, &caliv.components, link) {
            if (!component->script)
                continue;
            script_events(component->script, fds + component->fd_at, component->fd_count, now);
            const char *message = script_take_error(component->script);
            if (message)
                set_error(component, message, true);
        }
        if (fds[FD_INOTIFY].revents & POLLIN)
            directory_changed();
        if (fds[FD_PALETTE].revents && desk_watch_changed(&caliv.palette_watch, fds[FD_PALETTE].revents))
            palette_changed();
        clock_tick();
        wl_list_for_each_safe(component, next, &caliv.components, link) {
            if (component->script && script_dirty(component->script))
                component_build(component);
        }
        if (caliv.errors_changed)
            errors_update();
        if (caliv.errors_until > 0 && now_seconds() >= caliv.errors_until)
            errors_hide();
        else if (ready == 0)
            render_trim();
    }

    struct component *component, *next;
    wl_list_for_each_safe(component, next, &caliv.components, link) component_remove(component);
    component_close_surfaces(&caliv.errors);
    tree_free(&caliv.errors.tree);
    anim_free(caliv.errors.anims);
    struct output *output, *following;
    wl_list_for_each_safe(output, following, &caliv.outputs, link) output_destroy(output);
    render_finish();
    if (caliv.layer_shell)
        zwlr_layer_shell_v1_destroy(caliv.layer_shell);
    desk_globals_finish(&caliv.globals);
    wl_registry_destroy(caliv.registry);
    wl_display_disconnect(caliv.display);
    desk_watch_close(&caliv.palette_watch);
    if (caliv.inotify >= 0)
        close(caliv.inotify);
    if (signal_fd >= 0)
        close(signal_fd);
    free(caliv.fds);
    free(caliv.palette_path);
    free(caliv.directory);
    return status;
}

/* --snapshot: draw one component offscreen into a PNG, as it is once its
   animations have settled. */
static int snapshot(const char *path, const char *png, int width, int height, double scale)
{
    caliv.palette_path = desk_palette_path();
    theme_load();
    char error[2048];
    if (!render_init(NULL, error, sizeof error)) {
        fprintf(stderr, "caliv: %s\n", error);
        return 1;
    }
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    size_t length;
    char reason[1024];
    KeepStore *keep = keep_new();
    Script *script = NULL;
    char *source = script_read(path, &length, reason, sizeof reason);
    if (!source)
        snprintf(error, sizeof error, "%s: %s", name, reason);
    else
        script = script_open(name, source, length, &caliv.theme, keep, error, sizeof error);
    free(source);
    Tree tree = {0};
    if (!script || !script_build(script, &tree, error, sizeof error)) {
        fprintf(stderr, "caliv: %s\n", error);
        script_close(script);
        keep_free(keep);
        render_finish();
        free(caliv.palette_path);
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
            fprintf(stderr, "caliv: wrote %s (%d×%d)\n", png, pw, ph);
        } else {
            fprintf(stderr, "caliv: %s: %s\n", png, image.message);
        }
        free(pixels);
    }
    tree_free(&tree);
    script_close(script);
    keep_free(keep);
    render_finish();
    free(caliv.palette_path);
    return status;
}

static void usage(FILE *stream)
{
    fprintf(stream,
            "Usage: caliv [-d DIRECTORY]\n"
            "       caliv --snapshot COMPONENT.lua OUT.png [-w WIDTH] [-H HEIGHT] [-s SCALE]\n"
            "\n"
            "Draw the desktop's panels from the Lua components in DIRECTORY\n"
            "(default ~/.config/caliv), reloading each one when it's saved.\n"
            "\n"
            "  -d, --directory DIR   load components from DIR\n"
            "      --snapshot        draw one component offscreen into a PNG and exit\n"
            "  -w, --width N         the snapshot's width (default the component's, or 1280)\n"
            "  -H, --height N        the snapshot's height (default the component's)\n"
            "  -s, --scale S         the snapshot's scale (default 1)\n"
            "  -h, --help            show this help\n"
            "  -v, --version         show the version\n");
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"directory", required_argument, NULL, 'd'},
        {"snapshot", no_argument, NULL, 'S'},
        {"width", required_argument, NULL, 'w'},
        {"height", required_argument, NULL, 'H'},
        {"scale", required_argument, NULL, 's'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, 'v'},
        {NULL, 0, NULL, 0},
    };
    const char *directory = NULL;
    bool snap = false;
    int width = 0, height = 0;
    double scale = 1;
    int option;
    while ((option = getopt_long(argc, argv, "d:w:H:s:hv", options, NULL)) != -1) {
        char *end;
        switch (option) {
        case 'd':
            directory = optarg;
            break;
        case 'S':
            snap = true;
            break;
        case 'w':
        case 'H': {
            long value = strtol(optarg, &end, 10);
            if (*end || value < 1 || value > 16384) {
                fprintf(stderr, "caliv: %s isn't a size from 1 to 16384\n", optarg);
                return 2;
            }
            *(option == 'w' ? &width : &height) = (int)value;
            break;
        }
        case 's':
            scale = strtod(optarg, &end);
            if (*end || !(scale >= 0.25 && scale <= 8)) {
                fprintf(stderr, "caliv: %s isn't a scale from 0.25 to 8\n", optarg);
                return 2;
            }
            break;
        case 'h':
            usage(stdout);
            return 0;
        case 'v':
            puts("caliv " CALIV_VERSION);
            return 0;
        default:
            usage(stderr);
            return 2;
        }
    }
    if (snap) {
        if (argc - optind != 2) {
            usage(stderr);
            return 2;
        }
        return snapshot(argv[optind], argv[optind + 1], width, height, scale);
    }
    if (optind != argc) {
        usage(stderr);
        return 2;
    }
    char *default_directory = NULL;
    if (!directory) {
        default_directory = components_directory();
        if (!default_directory) {
            fprintf(stderr, "caliv: neither XDG_CONFIG_HOME nor HOME is set\n");
            return 1;
        }
        write_defaults(default_directory);
        directory = default_directory;
    }
    int status = run(directory);
    free(default_directory);
    return status;
}
