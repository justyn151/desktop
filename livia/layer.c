/* The layer shell, for callia: the wallpaper in background, the bar in top
   with its exclusive zone, cards, the OSD, the launcher and panels in
   overlay. Each output keeps its layer surfaces and the area their
   exclusive zones leave for windows (output->usable), which maximize,
   snapping and placement use. The topmost exclusive keyboard surface above
   the windows takes the keyboard; an on-demand one takes it when clicked;
   either gives it back to the focused window when it lets go. */
#define _GNU_SOURCE
#include "livia.h"

#include <stdlib.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#define LISTEN(signal, listener, handler) ((listener)->notify = (handler), wl_signal_add((signal), (listener)))

struct layer_surface {
    struct wl_list link; /* output->layers */
    struct wlr_layer_surface_v1 *surface;
    struct wlr_scene_layer_surface_v1 *scene;
    struct wlr_scene_tree *popups; /* Above the windows, whatever the layer. */
    struct output *output; /* NULL once its output is gone. */
    bool mapped;
    struct blur_surface *blur; /* The blur under it, blur.c's. */
    struct wl_listener commit, unmap, destroy;
};

static struct wlr_layer_surface_v1 *initial; /* Being configured for the first time. */

static struct wlr_scene_tree *layer_tree(enum zwlr_layer_shell_v1_layer layer)
{
    switch (layer) {
    case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND: return livia.layers[LAYER_BACKGROUND];
    case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM: return livia.layers[LAYER_BOTTOM];
    case ZWLR_LAYER_SHELL_V1_LAYER_TOP: return livia.layers[LAYER_TOP];
    default: return livia.layers[LAYER_OVERLAY];
    }
}

static struct wlr_scene_tree *popup_tree(enum zwlr_layer_shell_v1_layer layer)
{
    return layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP ? livia.layers[LAYER_TOP] : layer_tree(layer);
}

static bool counts(const struct layer_surface *layer)
{
    return layer->surface->initialized && (layer->mapped || layer->surface == initial);
}

/* Keyboard */

static struct layer_surface *top_exclusive(void)
{
    static const enum zwlr_layer_shell_v1_layer above[] = {ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
                                                           ZWLR_LAYER_SHELL_V1_LAYER_TOP};
    if (livia.locked)
        return NULL;
    for (size_t i = 0; i < 2; ++i) {
        struct output *output;
        wl_list_for_each(output, &livia.outputs, link) {
            struct layer_surface *layer;
            wl_list_for_each_reverse(layer, &output->layers, link) {
                if (layer->surface->current.layer == above[i] && layer->mapped &&
                    layer->surface->current.keyboard_interactive ==
                        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)
                    return layer;
            }
        }
    }
    return NULL;
}

static void focus_layer(struct wlr_layer_surface_v1 *surface)
{
    livia.layer_focus = surface;
    input_keyboard_enter(surface->surface);
}

/* The keyboard to where it belongs now: the topmost exclusive layer
   surface, or the one focused on demand, or the focused window. */
void layer_refocus(void)
{
    if (livia.locked)
        return;
    struct layer_surface *exclusive = top_exclusive();
    if (exclusive) {
        if (livia.layer_focus != exclusive->surface)
            focus_layer(exclusive->surface);
        return;
    }
    struct wlr_layer_surface_v1 *focus = livia.layer_focus;
    if (focus && focus->surface->mapped &&
        focus->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND)
        return;
    livia.layer_focus = NULL;
    struct window *window = window_focused();
    input_keyboard_enter(window && window->mapped && !window->minimized ? window_wlr_surface(window) : NULL);
}

/* A click on a layer surface that takes the keyboard gives it to it. */
void layer_click(struct wlr_surface *surface)
{
    struct wlr_layer_surface_v1 *layer = surface ? wlr_layer_surface_v1_try_from_wlr_surface(surface) : NULL;
    if (layer && layer->current.keyboard_interactive && !top_exclusive() && livia.layer_focus != layer)
        focus_layer(layer);
}

/* Arranging */

/* Along the top or bottom, the whole width: a bar. */
static bool spans_width(const struct wlr_layer_surface_v1_state *state)
{
    const uint32_t sides = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    return (state->anchor & sides) == sides;
}

/* Exclusive zones go bars first: a surface along the whole top or bottom
   before one along a side, so a dock on the left starts below the bar,
   whichever came first. */
static void arrange_pass(struct output *output, const struct wlr_box *full, struct wlr_box *usable, bool exclusive)
{
    for (int bars = exclusive ? 1 : 0; bars >= 0; --bars) {
        for (int level = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY; level >= ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND; --level) {
            struct layer_surface *layer;
            wl_list_for_each(layer, &output->layers, link) {
                const struct wlr_layer_surface_v1_state *state = &layer->surface->current;
                if ((int)state->layer != level || !counts(layer) || exclusive != (state->exclusive_zone > 0))
                    continue;
                if (exclusive && spans_width(state) != (bars == 1))
                    continue;
                wlr_scene_layer_surface_v1_configure(layer->scene, full, usable);
                wlr_scene_node_set_position(&layer->popups->node, layer->scene->tree->node.x,
                                            layer->scene->tree->node.y);
            }
        }
    }
}

/* Every layer surface on an output configured, exclusive zones first, and
   the windows arranged again if the area left for them changed. */
void layers_arrange(struct output *output)
{
    struct wlr_box full;
    wlr_output_layout_get_box(livia.layout, output->wlr_output, &full);
    if (wlr_box_empty(&full))
        return;
    struct wlr_box usable = full;
    arrange_pass(output, &full, &usable, true);
    arrange_pass(output, &full, &usable, false);
    if (!wlr_box_equal(&usable, &output->usable)) {
        output->usable = usable;
        window_arrange_all();
    }
    layer_refocus();
}

/* A popup of a layer surface: the box it must stay in, in the coordinates of
   the layer surface. False when the parent isn't one. */
bool layer_popup_box(struct wlr_surface *parent, struct wlr_box *box)
{
    struct wlr_layer_surface_v1 *surface = wlr_layer_surface_v1_try_from_wlr_surface(parent);
    struct layer_surface *layer = surface ? surface->data : NULL;
    if (!layer)
        return false;
    wlr_output_layout_get_box(livia.layout, layer->output->wlr_output, box);
    box->x -= layer->scene->tree->node.x;
    box->y -= layer->scene->tree->node.y;
    return true;
}

/* A mapped layer surface's rectangle, in layout coordinates. */
bool layer_box(struct wlr_surface *surface, struct wlr_box *box)
{
    struct wlr_layer_surface_v1 *layer_surface = wlr_layer_surface_v1_try_from_wlr_surface(surface);
    struct layer_surface *layer = layer_surface ? layer_surface->data : NULL;
    if (!layer || !layer->mapped || !layer->output)
        return false;
    *box = (struct wlr_box){layer->scene->tree->node.x, layer->scene->tree->node.y,
                            (int)layer_surface->current.actual_width, (int)layer_surface->current.actual_height};
    return box->width > 0 && box->height > 0;
}

struct wlr_scene_tree *layer_popup_parent(struct wlr_surface *parent)
{
    struct wlr_layer_surface_v1 *surface = wlr_layer_surface_v1_try_from_wlr_surface(parent);
    struct layer_surface *layer = surface ? surface->data : NULL;
    return layer ? layer->popups : NULL;
}

/* The surface's life */

static void layer_commit(struct wl_listener *listener, void *data)
{
    struct layer_surface *layer = wl_container_of(listener, layer, commit);
    struct wlr_layer_surface_v1 *surface = layer->surface;
    if (surface->initial_commit) {
        /* Configured from what it asks for now, before it's current. */
        struct wlr_layer_surface_v1_state current = surface->current;
        surface->current = surface->pending;
        initial = surface;
        layers_arrange(layer->output);
        initial = NULL;
        surface->current = current;
        return;
    }
    bool mapped = surface->surface->mapped;
    if ((!surface->current.committed && mapped == layer->mapped) || !layer->output)
        return;
    layer->mapped = mapped;
    struct wlr_scene_tree *tree = layer_tree(surface->current.layer);
    if (layer->scene->tree->node.parent != tree) {
        wlr_scene_node_reparent(&layer->scene->tree->node, tree);
        wlr_scene_node_reparent(&layer->popups->node, popup_tree(surface->current.layer));
    }
    layers_arrange(layer->output);
    input_pointer_focus(0);
}

static void layer_unmap(struct wl_listener *listener, void *data)
{
    struct layer_surface *layer = wl_container_of(listener, layer, unmap);
    layer->mapped = false;
    if (livia.layer_focus == layer->surface)
        livia.layer_focus = NULL;
    /* Arranged without it: wlroots forgets the configures of an unmapped
       surface, so it isn't sent one now. counts() leaves it out. */
    if (layer->output)
        layers_arrange(layer->output);
    else
        layer_refocus();
    input_pointer_focus(0);
}

static void layer_destroy(struct wl_listener *listener, void *data)
{
    struct layer_surface *layer = wl_container_of(listener, layer, destroy);
    if (livia.layer_focus == layer->surface)
        livia.layer_focus = NULL;
    wl_list_remove(&layer->link);
    wl_list_remove(&layer->commit.link);
    wl_list_remove(&layer->unmap.link);
    wl_list_remove(&layer->destroy.link);
    wlr_scene_node_destroy(&layer->popups->node);
    blur_surface_free(&layer->blur);
    layer->surface->data = NULL;
    struct output *output = layer->output;
    free(layer);
    if (output)
        layers_arrange(output);
}

void layer_new(struct wl_listener *listener, void *data)
{
    struct wlr_layer_surface_v1 *surface = data;
    if (!surface->output)
        surface->output = output_at(livia.cursor->x, livia.cursor->y);
    struct output *output = surface->output ? surface->output->data : NULL;
    struct layer_surface *layer = output ? calloc(1, sizeof *layer) : NULL;
    if (!layer) {
        wlr_layer_surface_v1_destroy(surface);
        return;
    }
    layer->surface = surface;
    layer->output = output;
    layer->scene = wlr_scene_layer_surface_v1_create(layer_tree(surface->pending.layer), surface);
    layer->popups = layer->scene ? wlr_scene_tree_create(popup_tree(surface->pending.layer)) : NULL;
    if (!layer->popups) {
        if (layer->scene)
            wlr_scene_node_destroy(&layer->scene->tree->node);
        free(layer);
        wlr_layer_surface_v1_destroy(surface);
        return;
    }
    surface->data = layer;
    wl_list_insert(output->layers.prev, &layer->link);
    /* After the scene's own listeners, so it has the commit first. */
    LISTEN(&surface->surface->events.commit, &layer->commit, layer_commit);
    LISTEN(&surface->surface->events.unmap, &layer->unmap, layer_unmap);
    LISTEN(&surface->events.destroy, &layer->destroy, layer_destroy);
    wlr_log(WLR_DEBUG, "livia: layer surface %s on %s", surface->namespace, surface->output->name);
}

/* Blur: whether a surface on the output wants it, and each one's turn. */
bool layers_blurred(struct output *output)
{
    struct layer_surface *layer;
    wl_list_for_each(layer, &output->layers, link) {
        if (layer->mapped && layer->surface->current.layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP &&
            blur_wants(layer->surface->namespace))
            return true;
    }
    return false;
}

void layers_blur(struct output *output, blur_layer_fn fn, void *data)
{
    struct layer_surface *layer;
    wl_list_for_each(layer, &output->layers, link)
        fn(data, layer->surface, layer->scene->tree, layer->mapped && layer->scene->tree->node.enabled, &layer->blur);
}

/* An output going: its layer surfaces are closed. */
void layers_close(struct output *output)
{
    struct layer_surface *layer, *next;
    wl_list_for_each_safe(layer, next, &output->layers, link) {
        layer->output = NULL;
        wl_list_remove(&layer->link);
        wl_list_init(&layer->link);
        wlr_layer_surface_v1_destroy(layer->surface);
    }
}
