#define _GNU_SOURCE
#include "caliv.h"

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
#include <unistd.h>
#include <dirent.h>

#include <wayland-client.h>

#include "desk.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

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
    Tree tree;   /* The last one that loaded; root NULL when none has. */
    char *error; /* Why the latest load failed, or NULL. */
    char *saved; /* The source of the last good load, as written to the saved copy. */
    size_t saved_length;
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

    char *directory;
    char *saved_directory; /* Each component's last good source, or NULL with -d. */
    int inotify;
    char *palette_path;
    DeskWatch palette_watch;
    Theme theme;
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

/* Surfaces */

enum {
    ANCHOR_TOP = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP,
    ANCHOR_BOTTOM = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
    ANCHOR_LEFT = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
    ANCHOR_RIGHT = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
};

/* The size to ask for: 0 along an axis anchored on both sides (the
   compositor fills it), else the Layer's width or height, else the
   content's. Also the exclusive zone. */
static void surface_request(const Tree *tree, int *width, int *height, int *exclusive)
{
    const LayerConfig *layer = &tree->layer;
    Node *root = tree->root;
    tree_layout(root, 0, 0, 1);
    bool fill_w = (layer->anchor & ANCHOR_LEFT) && (layer->anchor & ANCHOR_RIGHT);
    bool fill_h = (layer->anchor & ANCHOR_TOP) && (layer->anchor & ANCHOR_BOTTOM);
    *width = fill_w ? 0 : (int)ceilf(root->width >= 0 ? root->width : root->measured_w);
    *height = fill_h ? 0 : (int)ceilf(root->height >= 0 ? root->height : root->measured_h);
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
    if (!component->tree.root)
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
    tree_layout(component->tree.root, (float)window->width, (float)window->height, scale);
    render_draw(surface->target, width, height, scale, component->tree.root, component->error != NULL,
                role_color(DESK_URGENT));
    desk_window_present(window);
    if (!render_swap(surface->target))
        fprintf(stderr, "caliv: %s: can't show a frame\n", component->name);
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
}

/* Give the component a surface on each output its Layer asks for. */
static void component_open_surfaces(struct component *component)
{
    if (!component->tree.root || !caliv.layer_shell)
        return;
    const char *want = component->tree.layer.output;
    if (strcmp(want, "focused") == 0) {
        if (wl_list_empty(&component->surfaces))
            surface_create(component, NULL);
        return;
    }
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

static bool same_string(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

/* A new tree is in: keep the surfaces when only the size or the content
   changed, else make them again. */
static void component_apply(struct component *component, Tree *old)
{
    const LayerConfig *a = &component->tree.layer, *b = old->root ? &old->layer : NULL;
    bool same = b && a->layer == b->layer && a->anchor == b->anchor && memcmp(a->margin, b->margin, sizeof a->margin) == 0 &&
                same_string(a->output, b->output) && same_string(a->name_space, b->name_space);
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

/* The error panel */

static void errors_update(void)
{
    struct component *errors = &caliv.errors;
    Tree tree;
    if (!tree_init(&tree))
        return;
    int count = 0;
    struct component *component;
    wl_list_for_each(component, &caliv.components, link) count += component->error != NULL;
    if (count == 0) {
        tree_free(&tree);
        Tree old = errors->tree;
        errors->tree = (Tree){0};
        component_close_surfaces(errors);
        tree_free(&old);
        return;
    }
    /* A column of lines: the file in the urgent color, then its message. */
    int lines = 0;
    wl_list_for_each(component, &caliv.components, link) {
        if (!component->error)
            continue;
        lines += 1;
        for (const char *p = component->error; *p; ++p)
            lines += *p == '\n';
        lines += 1;
    }
    Node *root = tree_node(&tree, NODE_BOX, 1);
    Node *column = tree_node(&tree, NODE_COLUMN, lines + 1);
    if (!root || !column) {
        tree_free(&tree);
        return;
    }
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
        snprintf(heading, sizeof heading, "%s didn't load%s", component->name,
                 component->tree.root ? ": showing the last version that loaded" : "");
        title->text = tree_strdup(&tree, heading);
        title->font = tree_strdup(&tree, "monospace:bold");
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
    tree.root = root;
    /* Top right, below the bars (it keeps clear of their exclusive zones). */
    tree.layer = (LayerConfig){
        .layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        .anchor = ANCHOR_TOP | ANCHOR_RIGHT,
        .margin = {8, 8, 0, 0},
        .exclusive = 0,
        .output = "focused",
        .name_space = "caliv-errors",
    };
    Tree old = errors->tree;
    errors->tree = tree;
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

static char *saved_path(const struct component *component)
{
    char *path = NULL;
    if (!caliv.saved_directory || asprintf(&path, "%s/%s", caliv.saved_directory, component->name) < 0)
        return NULL;
    return path;
}

/* Keep a copy of source as the component's last good version, written only
   when it changed, so reloading after a palette change doesn't write. */
static void component_save(struct component *component, char *source, size_t length)
{
    if (component->saved && component->saved_length == length && memcmp(component->saved, source, length) == 0) {
        free(source);
        return;
    }
    free(component->saved);
    component->saved = source;
    component->saved_length = length;
    char *path = saved_path(component);
    if (!path)
        return;
    DeskAtomic atomic;
    int error = desk_mkdirs(caliv.saved_directory, 0700);
    if (error == 0)
        error = desk_atomic_open(&atomic, path, 0600);
    if (error == 0) {
        fwrite(source, 1, length, atomic.file);
        error = desk_atomic_commit(&atomic, true);
        desk_atomic_abort(&atomic);
    }
    if (error)
        fprintf(stderr, "caliv: can't keep a copy of %s in %s: %s\n", component->name, caliv.saved_directory,
                strerror(error));
    free(path);
}

/* When a component fails before any version of it has loaded, as when
   caliv starts with a broken file, show the copy saved the last time it
   loaded, so a mistake never leaves the screen without its bar. */
static bool component_load_saved(struct component *component, Tree *tree)
{
    char *path = saved_path(component);
    if (!path)
        return false;
    char error[2048];
    size_t length;
    char *source = tree_read(path, &length, error, sizeof error);
    free(path);
    bool ok = source && tree_load(component->name, source, length, &caliv.theme, tree, error, sizeof error);
    if (ok) {
        free(component->saved);
        component->saved = source;
        component->saved_length = length;
    } else {
        free(source);
    }
    return ok;
}

static void component_load(struct component *component)
{
    Tree tree;
    char error[2048], reason[1024];
    size_t length = 0;
    char *source = tree_read(component->path, &length, reason, sizeof reason);
    bool ok = false;
    if (!source)
        snprintf(error, sizeof error, "%s: %s", component->name, reason);
    else
        ok = tree_load(component->name, source, length, &caliv.theme, &tree, error, sizeof error);
    if (!ok) {
        free(source);
        fprintf(stderr, "caliv: %s\n", error);
        free(component->error);
        component->error = strdup(error);
        if (!component->tree.root && component_load_saved(component, &tree)) {
            fprintf(stderr, "caliv: %s: showing the last version that loaded\n", component->name);
            component->tree = tree;
            component_apply(component, &(Tree){0});
        }
        struct surface *surface;
        wl_list_for_each(surface, &component->surfaces, link) desk_window_redraw(&surface->window);
        return;
    }
    component_save(component, source, length);
    free(component->error);
    component->error = NULL;
    Tree old = component->tree;
    component->tree = tree;
    component_apply(component, &old);
    tree_free(&old);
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
        if (!component || asprintf(&component->path, "%s/%s", caliv.directory, name) < 0) {
            free(component);
            return;
        }
        component->name = strdup(name);
        wl_list_init(&component->surfaces);
        wl_list_insert(caliv.components.prev, &component->link);
    }
    component_load(component);
}

/* forget drops the saved copy too: the file was removed, not just closed. */
static void component_remove(struct component *component, bool forget)
{
    if (forget) {
        char *path = saved_path(component);
        if (path)
            unlink(path);
        free(path);
    }
    free(component->saved);
    component_close_surfaces(component);
    tree_free(&component->tree);
    wl_list_remove(&component->link);
    free(component->error);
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

static void components_reload_all(void)
{
    struct component *component;
    wl_list_for_each(component, &caliv.components, link) component_load(component);
    errors_update();
}

static void directory_changed(void)
{
    char buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    bool changed = false;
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
            if (!event->len || !is_component(event->name))
                continue;
            if (event->mask & (IN_DELETE | IN_MOVED_FROM)) {
                struct component *component = component_find(event->name);
                if (component) {
                    fprintf(stderr, "caliv: %s removed\n", event->name);
                    component_remove(component, true);
                    changed = true;
                }
            } else {
                fprintf(stderr, "caliv: reloading %s\n", event->name);
                component_add(event->name);
                changed = true;
            }
        }
    }
    if (changed)
        errors_update();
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

static void surfaces_update(void)
{
    struct component *component, *next;
    wl_list_for_each_safe(component, next, &caliv.components, link) {
        struct surface *surface, *following;
        wl_list_for_each_safe(surface, following, &component->surfaces, link) {
            if (surface->closed)
                surface_destroy(surface);
            else
                desk_window_update(&surface->window);
        }
    }
    struct surface *surface, *following;
    wl_list_for_each_safe(surface, following, &caliv.errors.surfaces, link) {
        if (surface->closed)
            surface_destroy(surface);
        else
            desk_window_update(&surface->window);
    }
}

static int run(const char *directory)
{
    caliv.directory = strdup(directory);
    wl_list_init(&caliv.outputs);
    wl_list_init(&caliv.components);
    wl_list_init(&caliv.errors.surfaces);
    caliv.errors.name = "";
    caliv.palette_path = desk_palette_path();
    theme_load();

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
        struct pollfd fds[] = {
            {wl_display_get_fd(caliv.display), POLLIN, 0},
            {caliv.inotify, POLLIN, 0},
            {caliv.palette_watch.fd, POLLIN, 0},
            {signal_fd, POLLIN, 0},
        };
        int ready = poll(fds, sizeof fds / sizeof *fds, 30000);
        if (ready < 0 && errno != EINTR) {
            wl_display_cancel_read(caliv.display);
            perror("caliv: poll");
            status = 1;
            break;
        }
        if (ready > 0 && (fds[0].revents & POLLIN)) {
            if (wl_display_read_events(caliv.display) < 0) {
                fprintf(stderr, "caliv: lost the Wayland display\n");
                status = 1;
                break;
            }
        } else {
            wl_display_cancel_read(caliv.display);
        }
        if (fds[0].revents & (POLLERR | POLLHUP)) {
            fprintf(stderr, "caliv: the Wayland display closed\n");
            status = 1;
            break;
        }
        if (wl_display_dispatch_pending(caliv.display) < 0) {
            fprintf(stderr, "caliv: Wayland error: %s\n", strerror(wl_display_get_error(caliv.display)));
            status = 1;
            break;
        }
        if (fds[1].revents & POLLIN)
            directory_changed();
        if (fds[2].revents && desk_watch_changed(&caliv.palette_watch, fds[2].revents)) {
            theme_load();
            components_reload_all();
        }
        if (fds[3].revents & POLLIN)
            caliv.running = false;
        if (ready == 0)
            render_trim();
    }

    struct component *component, *next;
    wl_list_for_each_safe(component, next, &caliv.components, link) component_remove(component, false);
    component_close_surfaces(&caliv.errors);
    tree_free(&caliv.errors.tree);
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
    free(caliv.palette_path);
    free(caliv.directory);
    free(caliv.saved_directory);
    return status;
}

/* --snapshot: draw one component offscreen into a PNG. */
static int snapshot(const char *path, const char *png, int width, int height, double scale)
{
    caliv.palette_path = desk_palette_path();
    theme_load();
    char error[2048];
    if (!render_init(NULL, error, sizeof error)) {
        fprintf(stderr, "caliv: %s\n", error);
        return 1;
    }
    Tree tree;
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    size_t length;
    char reason[1024];
    char *source = tree_read(path, &length, reason, sizeof reason);
    if (!source)
        snprintf(error, sizeof error, "%s: %s", name, reason);
    if (!source || !tree_load(name, source, length, &caliv.theme, &tree, error, sizeof error)) {
        fprintf(stderr, "caliv: %s\n", error);
        free(source);
        render_finish();
        return 1;
    }
    free(source);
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
        /* Saved copies only for the default directory, so trying components
           elsewhere with -d doesn't replace them. */
        const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
        if (state && state[0] == '/') {
            if (asprintf(&caliv.saved_directory, "%s/caliv/last-good", state) < 0)
                caliv.saved_directory = NULL;
        } else if (home && home[0]) {
            if (asprintf(&caliv.saved_directory, "%s/.local/state/caliv/last-good", home) < 0)
                caliv.saved_directory = NULL;
        }
        directory = default_directory;
    }
    int status = run(directory);
    free(default_directory);
    return status;
}
