/* Windows, xdg-shell's and (through xwayland.c) X11's, and xdg popups:
   placement, focus, stacking, maximize and fullscreen, tags, always on top
   and sticky. */
#include "livia.h"

#include <limits.h>
#include <stdlib.h>
#include <time.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <wlr/xwayland/xwayland.h>

struct popup {
    struct wlr_xdg_popup *xdg;
    struct wl_listener commit, destroy, reposition;
};

struct window *window_from_toplevel(struct wlr_xdg_toplevel *toplevel)
{
    if (!toplevel || !toplevel->base->data)
        return NULL;
    return ((struct wlr_scene_tree *)toplevel->base->data)->node.data;
}

/* What differs between an xdg toplevel and an X11 window */

struct wlr_surface *window_wlr_surface(const struct window *window)
{
    return window->xsurface ? window->xsurface->surface : window->toplevel->base->surface;
}

const char *window_title(const struct window *window)
{
    return window->xsurface ? window->xsurface->title : window->toplevel->title;
}

/* The app ID, or an X11 window's class. */
const char *window_app_id(const struct window *window)
{
    return window->xsurface ? window->xsurface->class : window->toplevel->app_id;
}

void window_close(struct window *window)
{
    if (window->xsurface)
        wlr_xwayland_surface_close(window->xsurface);
    else
        wlr_xdg_toplevel_send_close(window->toplevel);
}

/* The window itself inside its surface: xdg's may leave room for shadows. */
static struct wlr_box window_geometry(const struct window *window)
{
    if (!window->xsurface)
        return window->toplevel->base->geometry;
    struct wlr_surface *surface = window->xsurface->surface;
    return (struct wlr_box){0, 0, surface ? surface->current.width : 0, surface ? surface->current.height : 0};
}

static void window_set_activated(struct window *window, bool activated)
{
    if (window->xsurface) {
        wlr_xwayland_surface_activate(window->xsurface, activated);
        if (activated)
            wlr_xwayland_surface_restack(window->xsurface, NULL, XCB_STACK_MODE_ABOVE);
    } else {
        wlr_xdg_toplevel_set_activated(window->toplevel, activated);
    }
}

static int limit(int size, int min, int max)
{
    if (max > 0 && size > max)
        size = max;
    return size < (min > 1 ? min : 1) ? (min > 1 ? min : 1) : size;
}

/* A resize asked for: the window's size (without the title bar), within the
   least and most it allows. */
void window_resize(struct window *window, int width, int height)
{
    if (window->xsurface) {
        xcb_size_hints_t *hints = window->xsurface->size_hints;
        width = limit(width, hints ? hints->min_width : 0, hints ? hints->max_width : 0);
        height = limit(height, hints ? hints->min_height : 0, hints ? hints->max_height : 0);
        if (livia.grab.mode == GRAB_RESIZE && livia.grab.window == window) {
            window->resize_want_width = width, window->resize_want_height = height;
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            long ms = now.tv_sec * 1000L + now.tv_nsec / 1000000;
            /* Sent when it has drawn the last one, or a quarter second on. */
            if (window->resize_waiting && ms - window->resize_sent_ms < 250)
                return;
            window->resize_waiting = width != window->xsurface->width || height != window->xsurface->height;
            window->resize_sent_ms = ms;
        }
        struct wlr_box target = window_target(window);
        int border = window_border(window);
        wlr_xwayland_surface_configure(window->xsurface, (int16_t)(target.x + border),
                                       (int16_t)(target.y + border + window_title_height(window)), (uint16_t)width,
                                       (uint16_t)height);
        return;
    }
    const struct wlr_xdg_toplevel_state *state = &window->toplevel->current;
    wlr_xdg_toplevel_set_size(window->toplevel, limit(width, state->min_width, state->max_width),
                              limit(height, state->min_height, state->max_height));
}

/* The window a surface is the root of, xdg or X11. */
struct window *window_from_surface(struct wlr_surface *surface)
{
    if (!surface)
        return NULL;
    struct wlr_xdg_toplevel *toplevel = wlr_xdg_toplevel_try_from_wlr_surface(surface);
    if (toplevel)
        return window_from_toplevel(toplevel);
    struct wlr_xwayland_surface *xsurface = wlr_xwayland_surface_try_from_wlr_surface(surface);
    return xsurface ? xsurface->data : NULL;
}

/* The active window: it has the keyboard unless a layer surface or the
   lock does. */
struct window *window_focused(void)
{
    return livia.focused;
}

/* In a tile: tiling, not marked floating, not fullscreen or maximized. */
bool window_tiled(const struct window *window)
{
    return livia.tiling && !window->floating && !window->fullscreen && !window->maximized;
}

/* The title bar's height as shown: none without one, fullscreen or tiled. */
int window_title_height(const struct window *window)
{
    return window->decorated && !window->fullscreen && !window_tiled(window) ? TITLE_HEIGHT : 0;
}

/* The title bar in the floating box, which keeps it while tiled. */
int window_box_title(const struct window *window)
{
    return window->decorated ? TITLE_HEIGHT : 0;
}

/* Tiled, a border all round. */
int window_border(const struct window *window)
{
    return window_tiled(window) ? livia.config.border_width : 0;
}

static bool window_visible(const struct window *window)
{
    return window->mapped && !window->minimized && (window->sticky || (window->tags & livia.tags));
}

static void window_layout_or(struct window *window);

static bool keep_stack; /* Focus following the pointer raises nothing. */

static struct wlr_output *window_output(const struct window *window);
static void window_restack(struct window *window);

/* Raise it, activate it and give it the keyboard; NULL takes focus away. A
   fullscreen window goes under the one focused after it (Alt+Tab out of a
   game), and back over everything when it's focused again. */
void window_focus(struct window *window)
{
    struct window *previous = window_focused();
    if (window) {
        wl_list_remove(&window->link);
        wl_list_insert(&livia.windows, &window->link);
    }
    struct window *other;
    wl_list_for_each(other, &livia.windows, link)
        if (other->mapped && other->fullscreen)
            window_restack(other);
    if (window && !keep_stack)
        wlr_scene_node_raise_to_top(&window->tree->node);
    livia.focused = window;
    if (previous != window) {
        workspaces_changed();
        if (previous && previous->mapped) { /* One being unmapped gets no more configures. */
            window_set_activated(previous, false);
            decoration_update(previous);
        }
        if (window) {
            window_set_activated(window, true);
            decoration_update(window);
            window_set_urgent(window, false);
        }
    }
    /* The keyboard follows, unless the lock or an exclusive layer surface
       (callia's launcher, open) has it. A window clicked takes it back from
       an on-demand one. */
    if (livia.locked || (livia.layer_focus && livia.layer_focus->current.keyboard_interactive ==
                                                  ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE))
        return;
    if ((previous == window && !livia.layer_focus) || (!window && livia.layer_focus))
        return;
    livia.layer_focus = NULL;
    input_keyboard_enter(window ? window_wlr_surface(window) : NULL);
}

/* Tiling, focus follows the pointer, raising nothing (as in dwl). */
void window_hover(struct window *window)
{
    if (!livia.tiling || !window || !window->mapped || window == window_focused() || livia.locked)
        return;
    keep_stack = true;
    window_focus(window);
    keep_stack = false;
}

/* A tiled window dragged or resized floats, from where its tile was. */
void window_float_from_tile(struct window *window)
{
    if (!window_tiled(window))
        return;
    struct wlr_box tile = window->tile;
    window->floating = true;
    window->box = tile;
    window_layout_or(window);
}

/* The one focused most recently that can be seen, but not except. */
static void focus_top(const struct window *except)
{
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (window != except && window_visible(window)) {
            window_focus(window);
            return;
        }
    }
    window_focus(NULL);
}

/* The window and surface at a point in layout coordinates, with the point
   in the surface's own; NULL when it's the background. */
/* The window at a point, and what of it: a surface or a part of its frame. */
struct window *window_at(double lx, double ly, struct hit *hit)
{
    *hit = (struct hit){0};
    double sx, sy;
    struct wlr_scene_node *node = wlr_scene_node_at(&livia.scene->tree.node, lx, ly, &sx, &sy);
    if (!node)
        return NULL;
    struct window *window = NULL;
    for (struct wlr_scene_tree *tree = node->parent; tree && !window; tree = tree->node.parent)
        window = tree->node.data;
    struct wlr_scene_surface *scene_surface =
        node->type == WLR_SCENE_NODE_BUFFER ? wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node)) : NULL;
    if (scene_surface) {
        /* A window's, or a layer surface's or the lock's, with no window. */
        hit->part = PART_SURFACE;
        hit->surface = scene_surface->surface;
        hit->sx = sx, hit->sy = sy;
    } else if (!window || !(hit->part = decoration_hit(window, node, sx, sy, &hit->edges))) {
        return NULL;
    }
    hit->window = window;
    return window;
}

/* Geometry */

static void box_centre(const struct wlr_box *box, double *x, double *y)
{
    *x = box->x + box->width / 2.0, *y = box->y + box->height / 2.0;
}

/* The output a window belongs to: the one under its floating box's centre. */
static struct wlr_output *window_output(const struct window *window)
{
    double x, y;
    box_centre(&window->box, &x, &y);
    return output_at(x, y);
}

/* The part of an output windows go in: what the layer surfaces' exclusive
   zones (callia's bar) leave. */
struct wlr_box output_usable(struct wlr_output *output)
{
    struct wlr_box area = {0};
    struct output *o = output ? output->data : NULL;
    if (o && !wlr_box_empty(&o->usable))
        return o->usable;
    if (output)
        wlr_output_layout_get_box(livia.layout, output, &area);
    return area;
}

/* A half or a quarter of an area. */
static struct wlr_box snap_box(struct wlr_box area, uint32_t snap)
{
    struct wlr_box box = area;
    if (snap & WLR_EDGE_LEFT)
        box.width = area.width / 2;
    else if (snap & WLR_EDGE_RIGHT)
        box.x = area.x + area.width / 2, box.width = area.width - area.width / 2;
    if (snap & WLR_EDGE_TOP)
        box.height = area.height / 2;
    else if (snap & WLR_EDGE_BOTTOM)
        box.y = area.y + area.height / 2, box.height = area.height - area.height / 2;
    return box;
}

/* Where it's shown: all of its output fullscreen, the usable part maximized,
   a half or a quarter of that snapped, else its box. */
struct wlr_box window_target(const struct window *window)
{
    if (window->fullscreen) {
        struct wlr_box area = {0};
        struct wlr_output *output = window_output(window);
        if (output)
            wlr_output_layout_get_box(livia.layout, output, &area);
        return area;
    }
    if (window->maximized)
        return output_usable(window_output(window));
    if (window_tiled(window))
        return window->tile;
    if (window->snap)
        return snap_box(output_usable(window_output(window)), window->snap);
    return window->box;
}

/* The scene places the surface's origin; its geometry may start inside it (shadows). */
void window_position(struct window *window)
{
    struct wlr_box target = window_target(window), geometry = window_geometry(window);
    wlr_scene_node_set_position(&window->tree->node, target.x, target.y);
    int border = window_border(window), top = border + window_title_height(window);
    if (window->surface)
        wlr_scene_node_set_position(&window->surface->node, border - geometry.x, top - geometry.y);
    /* X11 apps place their menus from where they think they are. */
    struct wlr_xwayland_surface *x = window->xsurface;
    int left = target.x + border, y = target.y + top;
    if (x && window->mapped && (x->x != left || x->y != y))
        wlr_xwayland_surface_configure(x, (int16_t)left, (int16_t)y, x->width, x->height);
}

/* Fullscreen and over the bar and the other windows: while no window shown
   on its output has been focused since it was. */
static bool fullscreen_over(const struct window *window)
{
    if (!window->fullscreen)
        return false;
    struct wlr_output *output = window_output(window);
    const struct window *other;
    wl_list_for_each(other, &livia.windows, link) {
        if (other == window)
            return true;
        if (window_visible(other) && window_output(other) == output)
            return false;
    }
    return true;
}

static void window_restack(struct window *window)
{
    /* Fullscreen under another, with the tiles: those focused go over it. */
    enum layer layer = fullscreen_over(window)                ? LAYER_FULLSCREEN
                       : window->fullscreen                   ? LAYER_NORMAL
                       : window->on_top                       ? LAYER_ON_TOP
                       : livia.tiling && !window_tiled(window) ? LAYER_FLOAT
                                                              : LAYER_NORMAL;
    if (window->tree->node.parent != livia.layers[layer]) {
        wlr_scene_node_reparent(&window->tree->node, livia.layers[layer]);
        wlr_scene_node_raise_to_top(&window->tree->node);
    }
}

/* Tell the window its size and states, and put it where it goes. */
void window_arrange(struct window *window)
{
    if (!window->mapped)
        return;
    struct wlr_box target = window_target(window);
    if (window->xsurface) {
        /* Fullscreen the old way, it isn't told it's fullscreen: it never asked. */
        wlr_xwayland_surface_set_fullscreen(window->xsurface, window->fullscreen && !window->legacy_fullscreen);
        wlr_xwayland_surface_set_maximized(window->xsurface, window->maximized && !window->fullscreen,
                                           window->maximized && !window->fullscreen);
        int border = window_border(window), height = target.height - window_title_height(window) - 2 * border,
            width = target.width - 2 * border;
        if (window->maximized || window->fullscreen || window->snap || window_tiled(window))
            wlr_xwayland_surface_configure(window->xsurface, (int16_t)(target.x + border),
                                           (int16_t)(target.y + border + window_title_height(window)),
                                           (uint16_t)(width > 1 ? width : 1), (uint16_t)(height > 1 ? height : 1));
        else
            window_resize(window, width, height);
        window_restack(window);
        window_position(window);
        decoration_update(window);
        wlr_scene_node_set_enabled(&window->tree->node, window_visible(window));
        return;
    }
    /* Snapped or tiled, its edges meet others': square corners, no shadows. */
    bool edges_meet = window_tiled(window) || (window->snap && !window->maximized && !window->fullscreen);
    uint32_t tiled = edges_meet ? WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT : WLR_EDGE_NONE;
    bool maximized = window->maximized && !window->fullscreen;
    int border = window_border(window), width = target.width - 2 * border,
        height = target.height - window_title_height(window) - 2 * border;
    width = width > 1 ? width : 1, height = height > 1 ? height : 1;
    wlr_xdg_toplevel_set_fullscreen(window->toplevel, window->fullscreen);
    wlr_xdg_toplevel_set_maximized(window->toplevel, maximized);
    wlr_xdg_toplevel_set_tiled(window->toplevel, tiled);
    wlr_xdg_toplevel_set_size(window->toplevel, width, height);
    window_restack(window);
    window_position(window);
    decoration_update(window);
    wlr_scene_node_set_enabled(&window->tree->node, window_visible(window));
}

/* Whether a surface is on screen: a window's (or its popup's) only when the
   window is shown; any other, as far as livia knows. For idle inhibit. */
bool window_surface_visible(struct wlr_surface *surface)
{
    struct wlr_surface *root = wlr_surface_get_root_surface(surface);
    struct wlr_xdg_surface *xdg = wlr_xdg_surface_try_from_wlr_surface(root);
    while (xdg && xdg->role == WLR_XDG_SURFACE_ROLE_POPUP && xdg->popup->parent)
        xdg = wlr_xdg_surface_try_from_wlr_surface(root = wlr_surface_get_root_surface(xdg->popup->parent));
    struct window *window = window_from_surface(root);
    return window ? window_visible(window) : surface->mapped;
}

/* Whether a window shown overlaps box (layout coordinates): its frame,
   where it's going. */
bool window_covers(const struct wlr_box *box)
{
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (!window_visible(window))
            continue;
        struct wlr_box target = window_target(window), overlap;
        if (wlr_box_intersection(&overlap, &target, box))
            return true;
    }
    return false;
}

/* Brought forward when it asks (xdg-activation): restored, its tag shown,
   focused. */
void window_activate(struct window *window)
{
    if (window->minimized)
        window_set_minimized(window, false);
    if (!window_visible(window) && window->tags) {
        int tag = 0;
        while (!(window->tags & (1u << tag)))
            ++tag;
        window_view(tag);
    }
    window_focus(window);
    input_pointer_focus(0);
}

static void tile_all(void);

/* After the outputs or the bar's exclusive zone change. */
void window_arrange_all(void)
{
    if (livia.tiling)
        tile_all();
    struct window *window;
    wl_list_for_each(window, &livia.windows, link)
        window_arrange(window);
}

/* Dragging a maximized, fullscreen or snapped window: it goes back to its
   box under the pointer, which keeps its place across the window. */
void window_restore_under(struct window *window, double x, double y)
{
    if (!window->maximized && !window->fullscreen && !window->snap)
        return;
    struct wlr_box shown = window_target(window);
    double across = shown.width > 0 ? (x - shown.x) / shown.width : 0.5, down = y - shown.y;
    if (down > window->box.height / 2.0)
        down = window->box.height / 2.0;
    window->box.x = (int)(x - across * window->box.width);
    window->box.y = (int)(y - down);
    window->maximized = window->fullscreen = window->legacy_fullscreen = false;
    window->snap = 0;
    window_arrange(window);
}

/* A snapped window becomes a floating one of the same place and size: before
   it's resized. */
void window_float_in_place(struct window *window)
{
    if (!window->snap || window->maximized || window->fullscreen)
        return;
    window->box = window_target(window);
    window->snap = 0;
    window_arrange(window);
}

/* Snapping */

#define SNAP_EDGE 8 /* The pointer this near an edge snaps to it, */
#define SNAP_CORNER 96 /* and this near a corner, along an edge, to a quarter. */

/* Where a window dragged with the pointer at x, y would snap, and the box
   it would take; 0 for nowhere. Only at an edge with no output past it. */
uint32_t window_snap_zone(double x, double y, struct wlr_box *shown)
{
    struct wlr_output *output = wlr_output_layout_output_at(livia.layout, x, y);
    if (!output)
        return 0;
    struct wlr_box full;
    wlr_output_layout_get_box(livia.layout, output, &full);
    int right = full.x + full.width, bottom = full.y + full.height;
    bool at_left = x < full.x + SNAP_EDGE && !wlr_output_layout_contains_point(livia.layout, NULL, full.x - 1, y);
    bool at_right = x >= right - SNAP_EDGE && !wlr_output_layout_contains_point(livia.layout, NULL, right, y);
    bool at_top = y < full.y + SNAP_EDGE && !wlr_output_layout_contains_point(livia.layout, NULL, x, full.y - 1);
    bool at_bottom = y >= bottom - SNAP_EDGE && !wlr_output_layout_contains_point(livia.layout, NULL, x, bottom);
    bool near_top = y < full.y + SNAP_CORNER, near_bottom = y >= bottom - SNAP_CORNER;
    bool near_left = x < full.x + SNAP_CORNER, near_right = x >= right - SNAP_CORNER;
    uint32_t zone = 0;
    if (at_left || at_right) {
        zone = at_left ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT;
        zone |= near_top ? WLR_EDGE_TOP : near_bottom ? WLR_EDGE_BOTTOM : 0;
    } else if (at_top || at_bottom) {
        uint32_t edge = at_top ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM;
        zone = near_left ? edge | WLR_EDGE_LEFT : near_right ? edge | WLR_EDGE_RIGHT : at_top ? SNAP_MAXIMIZE : 0;
    }
    struct wlr_box area = output_usable(output);
    *shown = zone == SNAP_MAXIMIZE ? area : snap_box(area, zone);
    return zone;
}

static int clamp_start(int start, int size, int area_start, int area_size)
{
    if (size >= area_size || start < area_start)
        return area_start;
    return start + size > area_start + area_size ? area_start + area_size - size : start;
}

/* Snapped on an output. Its box moves onto it, centred if it was on another,
   so restoring it later brings it back there whole. */
void window_snap(struct window *window, uint32_t zone, struct wlr_output *output)
{
    if (!zone || !output)
        return;
    struct wlr_box area = output_usable(output);
    if (window_output(window) != output) {
        window->box.x = area.x + (area.width - window->box.width) / 2;
        window->box.y = area.y + (area.height - window->box.height) / 2;
    }
    window->box.x = clamp_start(window->box.x, window->box.width, area.x, area.width);
    window->box.y = clamp_start(window->box.y, window->box.height, area.y, area.height);
    window->fullscreen = window->legacy_fullscreen = false;
    window->maximized = zone == SNAP_MAXIMIZE;
    window->snap = zone == SNAP_MAXIMIZE ? 0 : zone;
    window_arrange(window);
}

/* From the keyboard: left and right halves, up maximizes, down restores. */
void window_snap_direction(enum direction direction)
{
    struct window *window = window_focused();
    if (!window || window->fullscreen)
        return;
    switch (direction) {
    case DIRECTION_LEFT: window_snap(window, WLR_EDGE_LEFT, window_output(window)); break;
    case DIRECTION_RIGHT: window_snap(window, WLR_EDGE_RIGHT, window_output(window)); break;
    case DIRECTION_UP: window_snap(window, SNAP_MAXIMIZE, window_output(window)); break;
    case DIRECTION_DOWN:
        window->maximized = false;
        window->snap = 0;
        window_arrange(window);
        break;
    }
    input_pointer_focus(0);
}

/* Edge resistance: an edge moving across a line stops on it until it's
   RESIST pixels past. */

#define RESIST 12

static bool resist_edge(int start, int *edge, int line)
{
    if ((start > line && *edge < line && line - *edge <= RESIST) ||
        (start < line && *edge > line && *edge - line <= RESIST)) {
        *edge = line;
        return true;
    }
    return false;
}

/* Along one axis: a box from START (FROM before the drag) of SIZE, against
   the lines a low edge stops at (LOW) and a high edge (HIGH). */
static void resist_axis(int *start, int from, int size, const int *low, size_t lows, const int *high, size_t highs)
{
    int edge = *start;
    for (size_t i = 0; i < lows; ++i) {
        if (resist_edge(from, &edge, low[i])) {
            *start = edge;
            return;
        }
    }
    edge = *start + size;
    for (size_t i = 0; i < highs; ++i) {
        if (resist_edge(from + size, &edge, high[i])) {
            *start = edge - size;
            return;
        }
    }
}

#define LINES_MAX 64

/* A moved window, to go to x, y from FROM: stopped at the outputs' edges
   and the edges of the windows beside it. */
void window_resist(const struct window *window, const struct wlr_box *from, int *x, int *y)
{
    int left[LINES_MAX], right[LINES_MAX], top[LINES_MAX], bottom[LINES_MAX];
    size_t lefts = 0, rights = 0, tops = 0, bottoms = 0;
    int w = from->width, h = from->height;
    struct output *output;
    wl_list_for_each(output, &livia.outputs, link) {
        struct wlr_box o;
        wlr_output_layout_get_box(livia.layout, output->wlr_output, &o);
        if (lefts < LINES_MAX && o.y < *y + h && *y < o.y + o.height)
            left[lefts++] = o.x, right[rights++] = o.x + o.width;
        if (tops < LINES_MAX && o.x < *x + w && *x < o.x + o.width)
            top[tops++] = o.y, bottom[bottoms++] = o.y + o.height;
    }
    /* Another window's right edge stops this one's left, and so on. */
    struct window *other;
    wl_list_for_each(other, &livia.windows, link) {
        if (other == window || !window_visible(other) || other->fullscreen)
            continue;
        struct wlr_box b = window_target(other);
        if (lefts < LINES_MAX && b.y < *y + h && *y < b.y + b.height)
            left[lefts++] = b.x + b.width, right[rights++] = b.x;
        if (tops < LINES_MAX && b.x < *x + w && *x < b.x + b.width)
            top[tops++] = b.y + b.height, bottom[bottoms++] = b.y;
    }
    resist_axis(x, from->x, w, left, lefts, right, rights);
    resist_axis(y, from->y, h, top, tops, bottom, bottoms);
}

/* Tiling */

/* Its share of the gaps: none with one slot, never more than there's room. */
static int inner_gap(int length, int slots)
{
    int gap = livia.gaps_off ? 0 : livia.config.gap_inner + livia.gap_change;
    if (gap < 0 || slots < 2)
        return 0;
    int room = (length - slots) / (slots - 1);
    return gap < room ? gap : room > 0 ? room : 0;
}

#define TILES_MAX 256

static bool tiles_on(const struct window *window, struct wlr_output *output)
{
    return window->mapped && window_visible(window) && window_tiled(window) && window_output(window) == output;
}

/* PARENT's next child in the split tree after order AFTER, among those with
   a tile here or below them. */
static struct window *next_child(const struct window *parent, long after)
{
    struct window *window, *best = NULL;
    wl_list_for_each(window, &livia.windows, link) {
        if (window->split_parent == parent && window->split_live && window->order > after &&
            (!best || window->order < best->order))
            best = window;
    }
    return best;
}

/* CHILD's split of REGION: along its longer side, or the way toggle-split
   set, at CHILD's ratio (a half to start). REGION keeps the first part,
   SECOND gets the other, a gap between. Kept in CHILD for dragging. */
static void split_box(struct window *child, struct wlr_box *region, struct wlr_box *second)
{
    *second = *region;
    bool across = child->split_dir == SPLIT_ACROSS   ? true
                  : child->split_dir == SPLIT_DOWN ? false
                                                   : region->width >= region->height;
    int length = across ? region->width : region->height, gap = inner_gap(length, 2);
    int first = (int)((length - gap) * child->split_ratio + 0.5);
    if (first > length - gap - 1)
        first = length - gap - 1;
    if (first < 1)
        first = 1;
    int rest = length - first - gap > 1 ? length - first - gap : 1;
    child->split_region = *region;
    child->split_across = across;
    child->split_shown = true;
    if (across) {
        region->width = first, second->x += first + gap, second->width = rest;
        child->split_end = region->x + first, child->split_at = second->x;
    } else {
        region->height = first, second->y += first + gap, second->height = rest;
        child->split_end = region->y + first, child->split_at = second->y;
    }
}

/* Hyprland's dwindle: WINDOW was split by each of its children in turn,
   each taking half of what it had left, the child's own children splitting
   that half. A window without a tile here (another output or tag, floating,
   minimized) leaves its space to its children, the last of them holding
   what's left, as Hyprland gives a closed window's space to its sibling. */
static void tile_tree(struct window *window, struct wlr_box region, struct wlr_output *output, int depth)
{
    if (depth > TILES_MAX)
        return;
    bool here = window && tiles_on(window, output);
    struct window *child = next_child(window, LONG_MIN);
    while (child) {
        struct window *next = next_child(window, child->order);
        if (!here && !next) {
            tile_tree(child, region, output, depth + 1);
            return;
        }
        struct wlr_box second;
        split_box(child, &region, &second);
        tile_tree(child, second, output, depth + 1);
        child = next;
    }
    if (here)
        window->tile = region;
}

/* The tiles on one output, within the outer gaps. */
static void tile_output(struct wlr_output *output)
{
    struct window *window;
    bool any = false;
    wl_list_for_each(window, &livia.windows, link)
        window->split_live = false;
    wl_list_for_each(window, &livia.windows, link) {
        if (!tiles_on(window, output))
            continue;
        any = true;
        struct window *up = window;
        for (int depth = 0; up && !up->split_live && depth <= TILES_MAX; ++depth, up = up->split_parent)
            up->split_live = true;
    }
    if (!any)
        return;
    struct wlr_box area = output_usable(output);
    int outer = livia.gaps_off ? 0 : livia.config.gap_outer + livia.gap_change;
    if (outer > 0) {
        int x = outer < (area.width - 1) / 2 ? outer : (area.width - 1) / 2;
        int y = outer < (area.height - 1) / 2 ? outer : (area.height - 1) / 2;
        area.x += x, area.y += y, area.width -= 2 * x, area.height -= 2 * y;
    }
    tile_tree(NULL, area, output, 0);
}

/* A new window splits the focused one, or else the newest tiled on OUTPUT. */
static void split_attach(struct window *window, struct wlr_output *output)
{
    struct window *parent = window_focused(), *other;
    if (!parent || parent == window || !parent->mapped || parent->floating || !window_visible(parent)) {
        parent = NULL;
        wl_list_for_each(other, &livia.windows, link) {
            if (other != window && other->mapped && !other->floating && window_visible(other) &&
                window_output(other) == output && (!parent || other->order > parent->order))
                parent = other;
        }
    }
    window->split_parent = parent;
    window->order = ++livia.next_order;
    window->split_ratio = 0.5f;
    window->split_dir = SPLIT_AUTO;
}

/* Out of the tree, its place to its last child, which takes its earlier
   siblings as its first children: the other tiles stay where they were. */
static void split_detach(struct window *window)
{
    struct window *last = NULL, *other;
    wl_list_for_each(other, &livia.windows, link) {
        if (other->split_parent == window && (!last || other->order > last->order))
            last = other;
    }
    if (last) {
        wl_list_for_each(other, &livia.windows, link) {
            if (other->split_parent == window && other != last)
                other->split_parent = last;
        }
        last->split_parent = window->split_parent;
        last->order = window->order;
        last->split_ratio = window->split_ratio, last->split_dir = window->split_dir;
    }
    window->split_parent = NULL;
}

/* Two windows trade places in the tree. */
static void split_swap(struct window *a, struct window *b)
{
    struct window *other;
    wl_list_for_each(other, &livia.windows, link) {
        if (other == a || other == b)
            continue;
        if (other->split_parent == a)
            other->split_parent = b;
        else if (other->split_parent == b)
            other->split_parent = a;
    }
    struct window *parent = a->split_parent;
    a->split_parent = b->split_parent == a ? b : b->split_parent;
    b->split_parent = parent == b ? a : parent;
    long order = a->order;
    a->order = b->order, b->order = order;
    float ratio = a->split_ratio;
    a->split_ratio = b->split_ratio, b->split_ratio = ratio;
    enum split_dir dir = a->split_dir;
    a->split_dir = b->split_dir, b->split_dir = dir;
}

/* Dropped on B, tiled A trades places with it. */
void window_swap_tiles(struct window *a, struct window *b)
{
    split_swap(a, b);
    window_layout();
}

/* The split at one edge of WINDOW's tile, ACROSS (a vertical line) or not:
   the one on the side SIDE (true: right or bottom), else the other. */
static struct window *split_at_edge(const struct window *window, bool across, bool side)
{
    const struct wlr_box *tile = &window->tile;
    for (int pass = 0; pass < 2; ++pass, side = !side) {
        struct window *other;
        wl_list_for_each(other, &livia.windows, link) {
            if (!other->split_shown || other->split_across != across)
                continue;
            const struct wlr_box *r = &other->split_region;
            int start = across ? tile->x : tile->y, end = start + (across ? tile->width : tile->height);
            bool along = across ? r->y <= tile->y && tile->y + tile->height <= r->y + r->height
                                : r->x <= tile->x && tile->x + tile->width <= r->x + r->width;
            if (along && (side ? end == other->split_end : start == other->split_at))
                return other;
        }
    }
    return NULL;
}

/* The splits a drag from X,Y over tiled WINDOW moves: the vertical and the
   horizontal lines at its edges nearest the pointer. False with neither. */
bool window_splits_near(const struct window *window, double x, double y, struct window **across,
                        struct window **down)
{
    if (!window_tiled(window))
        return false;
    const struct wlr_box *tile = &window->tile;
    *across = split_at_edge(window, true, x >= tile->x + tile->width / 2.0);
    *down = split_at_edge(window, false, y >= tile->y + tile->height / 2.0);
    return *across || *down;
}

/* SPLIT's line moved to POS (x for one across, y otherwise). */
void window_split_drag(struct window *split, double pos)
{
    const struct wlr_box *r = &split->split_region;
    int start = split->split_across ? r->x : r->y, length = split->split_across ? r->width : r->height;
    int gap = split->split_at - split->split_end;
    if (length - gap < 2)
        return;
    float ratio = (float)((pos - start - gap / 2.0) / (length - gap));
    split->split_ratio = ratio < 0.05f ? 0.05f : ratio > 0.95f ? 0.95f : ratio;
    window_layout();
}

/* Hyprland's togglesplit: the focused window's split, side by side or one
   above the other; a window that split none, the first that split it. */
void window_toggle_split(void)
{
    struct window *window = window_focused(), *split = NULL;
    if (!window || !window_tiled(window))
        return;
    if (window->split_parent && window->split_shown) {
        split = window;
    } else {
        struct window *other;
        wl_list_for_each(other, &livia.windows, link) {
            if (other->split_parent == window && other->split_shown && (!split || other->order < split->order))
                split = other;
        }
    }
    if (!split)
        return;
    split->split_dir = split->split_across ? SPLIT_DOWN : SPLIT_ACROSS;
    window_layout();
}

static void tile_all(void)
{
    struct output *output;
    struct window *window;
    wl_list_for_each(window, &livia.windows, link)
        window->split_shown = false;
    wl_list_for_each(output, &livia.outputs, link)
        tile_output(output->wlr_output);
}

/* Tiling, the tiles laid out again, and WINDOW (which may just have left
   them); floating windows stay as they are. Floating, only WINDOW. */
static void window_layout_or(struct window *window)
{
    if (!livia.tiling) {
        if (window)
            window_arrange(window);
        return;
    }
    tile_all();
    struct window *other;
    wl_list_for_each(other, &livia.windows, link) {
        if (other == window || (window_tiled(other) && window_visible(other)))
            window_arrange(other);
    }
}

void window_layout(void)
{
    window_layout_or(NULL);
}

void window_set_floating(struct window *window, bool floating)
{
    window->floating = floating;
    window_layout_or(window);
    input_pointer_focus(0);
    workspaces_changed();
}

/* Floating or tiling for the whole desktop. Every window keeps its
   floating box, so floating again puts each back where it was. */
void window_set_mode(bool tiling)
{
    if (livia.tiling == tiling)
        return;
    livia.tiling = tiling;
    window_arrange_all();
    input_pointer_focus(0);
    workspaces_changed();
    mode_changed();
}

void window_toggle_mode(void)
{
    window_set_mode(!livia.tiling);
}

void window_gaps(int step)
{
    livia.gap_change += step;
    int least = livia.config.gap_inner < livia.config.gap_outer ? livia.config.gap_inner : livia.config.gap_outer;
    if (livia.gap_change < -least)
        livia.gap_change = -least;
    livia.gaps_off = false;
    window_layout();
}

void window_toggle_gaps(void)
{
    livia.gaps_off = !livia.gaps_off;
    window_layout();
}

void window_set_maximized(struct window *window, bool maximized)
{
    workspaces_changed();
    window->maximized = maximized;
    window_layout_or(window);
}

void window_set_fullscreen(struct window *window, bool fullscreen)
{
    workspaces_changed();
    window->fullscreen = fullscreen;
    window->legacy_fullscreen = false;
    window_layout_or(window);
}

/* [appearance] title_bar_height saved: each floating box keeps the
   window's own size, its bar redrawn at the new height. */
void window_title_height_changed(int old)
{
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (!window->decorated)
            continue;
        window->box.height += TITLE_HEIGHT - old;
        window->drawn.stale = true;
    }
}

void window_set_on_top(struct window *window, bool on_top)
{
    window->on_top = on_top;
    window_arrange(window);
}

void window_set_sticky(struct window *window, bool sticky)
{
    window->sticky = sticky;
    window_layout_or(window);
    if (!window_visible(window) && window_focused() == window)
        focus_top(window);
}

/* Minimizing: hidden until it's restored (by key until callia's taskbar). */
void window_set_minimized(struct window *window, bool minimized)
{
    if (window->minimized == minimized)
        return;
    window->minimized = minimized;
    if (minimized)
        window->minimized_order = ++livia.minimized_count;
    /* X told too (WM_STATE Iconic or Normal): a game that minimized itself
       on losing focus (Unity through Wine) waits for it before it goes on. */
    if (window->xsurface)
        wlr_xwayland_surface_set_minimized(window->xsurface, minimized);
    wlr_scene_node_set_enabled(&window->tree->node, window_visible(window));
    window_layout();
    if (minimized && window_focused() == window)
        focus_top(window);
    else if (!minimized && window_visible(window))
        window_focus(window);
    input_pointer_focus(0);
    protocols_idle_check();
    workspaces_changed();
}

/* The one minimized last, of those on the tag shown. */
void window_restore_minimized(void)
{
    struct window *window, *last = NULL;
    wl_list_for_each(window, &livia.windows, link) {
        if (window->mapped && window->minimized && (window->sticky || (window->tags & livia.tags)) &&
            (!last || window->minimized_order > last->minimized_order))
            last = window;
    }
    if (last)
        window_set_minimized(last, false);
}

/* Tags */

void window_view(int tag)
{
    livia.tags = 1u << tag;
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (window->mapped)
            wlr_scene_node_set_enabled(&window->tree->node, window_visible(window));
    }
    window_layout();
    struct window *focused = window_focused();
    if (!focused || !window_visible(focused))
        focus_top(NULL);
    input_pointer_focus(0);
    protocols_idle_check();
    workspaces_changed();
}

void window_tag(struct window *window, int tag)
{
    window->tags = 1u << tag;
    wlr_scene_node_set_enabled(&window->tree->node, window_visible(window));
    window_layout();
    if (!window_visible(window) && window_focused() == window)
        focus_top(window);
    input_pointer_focus(0);
    protocols_idle_check();
    workspaces_changed();
}

/* Directions: the nearest window whose centre is that way, sideways
   distance counting twice. */
static struct window *window_toward(const struct window *from, enum direction direction)
{
    double fx, fy;
    struct wlr_box shown = window_target(from);
    box_centre(&shown, &fx, &fy);
    struct window *best = NULL, *window;
    double best_score = 0;
    wl_list_for_each(window, &livia.windows, link) {
        if (window == from || !window_visible(window))
            continue;
        double x, y;
        shown = window_target(window);
        box_centre(&shown, &x, &y);
        double ahead, aside;
        switch (direction) {
        case DIRECTION_LEFT: ahead = fx - x, aside = y - fy; break;
        case DIRECTION_RIGHT: ahead = x - fx, aside = y - fy; break;
        case DIRECTION_UP: ahead = fy - y, aside = x - fx; break;
        default: ahead = y - fy, aside = x - fx; break;
        }
        if (ahead <= 0)
            continue;
        double score = ahead + 2 * (aside < 0 ? -aside : aside);
        if (!best || score < best_score)
            best = window, best_score = score;
    }
    return best;
}

void window_focus_direction(enum direction direction)
{
    struct window *focused = window_focused(), *target = focused ? window_toward(focused, direction) : NULL;
    if (target) {
        window_focus(target);
        input_pointer_focus(0);
    }
}

/* Floating, a swap trades places and sizes, snapped and maximized too. */
void window_swap_direction(enum direction direction)
{
    struct window *focused = window_focused(), *target = focused ? window_toward(focused, direction) : NULL;
    if (!target)
        return;
    if (window_tiled(focused) && window_tiled(target)) {
        /* Tiled, they trade places in the tree. */
        split_swap(focused, target);
        window_layout();
        input_pointer_focus(0);
        return;
    }
    struct wlr_box box = focused->box;
    focused->box = target->box;
    target->box = box;
    uint32_t snap = focused->snap;
    focused->snap = target->snap, target->snap = snap;
    bool maximized = focused->maximized;
    focused->maximized = target->maximized, target->maximized = maximized;
    window_arrange(focused);
    window_arrange(target);
    input_pointer_focus(0);
}

/* Mapping */

/* Centred on the output under the pointer, kept on it when it's too big. */
static void place_centred(struct window *window, struct wlr_output *output)
{
    struct wlr_box area = output_usable(output);
    window->box.x = area.x + (area.width - window->box.width) / 2;
    window->box.y = area.y + (area.height - window->box.height) / 2;
    if (window->box.x < area.x)
        window->box.x = area.x;
    if (window->box.y < area.y)
        window->box.y = area.y;
}

/* Mapped, its size width by height (without the title bar): placed, shown
   and focused. A dialog goes over its parent. */
static struct wlr_output *output_named(const char *name)
{
    struct output *output;
    wl_list_for_each(output, &livia.outputs, link)
        if (name && strcmp(output->wlr_output->name, name) == 0 && wlr_output_layout_get(livia.layout, output->wlr_output))
            return output->wlr_output;
    return NULL;
}

void window_show(struct window *window, struct window *parent, int width, int height, bool maximized,
                 bool fullscreen)
{
    window->mapped = true;
    struct rule_result rule;
    config_rules(window_app_id(window), window_title(window), &rule);
    window->tags = parent ? parent->tags : rule.tag != UNSET ? 1u << rule.tag : livia.tags;
    window->box.width = width, window->box.height = height + window_box_title(window);
    if (rule.width && !parent)
        window->box.width = rule.width, window->box.height = rule.height + window_box_title(window);
    struct wlr_output *output = output_named(rule.monitor);
    if (!output)
        output = output_at(livia.cursor->x, livia.cursor->y);
    /* In tiling mode a dialog, a window of one size, or one a rule says, floats. */
    window->floating = window->floating || parent;
    if (rule.floating != UNSET && !parent)
        window->floating = rule.floating;
    if (rule.on_top != UNSET)
        window->on_top = rule.on_top;
    if (rule.sticky != UNSET)
        window->sticky = rule.sticky;
    split_attach(window, output);
    double x, y;
    box_centre(&window->box, &x, &y);
    if (parent) {
        /* A dialog: over its parent. */
        double px, py;
        box_centre(&parent->box, &px, &py);
        window->box.x = (int)(px - window->box.width / 2.0), window->box.y = (int)(py - window->box.height / 2.0);
    } else if (rule.x != UNSET && output) {
        struct wlr_box area = output_usable(output);
        window->box.x = area.x + rule.x, window->box.y = area.y + rule.y;
    } else if (rule.centred || rule.monitor || rule.width || !window->placed ||
               !wlr_output_layout_contains_point(livia.layout, NULL, x, y)) {
        place_centred(window, output);
    }
    window->maximized = maximized;
    window->fullscreen = fullscreen;
    const char *app_id = window_app_id(window), *title = window_title(window);
    wlr_log(WLR_DEBUG, "livia: mapped %s (%s), %dx%d at %d,%d%s%s", app_id ? app_id : "?", title ? title : "", width,
            height, window->box.x, window->box.y, window->decorated ? ", with a title bar" : "",
            window->xsurface ? ", X11" : "");
    window_layout_or(window);
    toplevels_add(window);
    if (window_visible(window))
        window_focus(window);
    input_pointer_focus(0);
    protocols_idle_check();
    workspaces_changed();
}

static void window_map(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, map);
    struct wlr_xdg_toplevel *toplevel = window->toplevel;
    struct wlr_box geometry = toplevel->base->geometry;
    const struct wlr_xdg_toplevel_state *state = &toplevel->current;
    if (state->min_width > 0 && state->min_width == state->max_width && state->min_height == state->max_height)
        window->floating = true; /* One size only: it floats over the tiles. */
    window_show(window, window_from_toplevel(toplevel->parent), geometry.width, geometry.height,
                toplevel->requested.maximized, toplevel->requested.fullscreen);
}

/* Unmapped: hidden, its place remembered when it has one of its own. */
void window_hide(struct window *window, bool remember)
{
    bool focused = window_focused() == window;
    if (livia.grab.window == window)
        input_grab_end();
    window->mapped = false;
    if (livia.hover == window)
        livia.hover = NULL, window->hover = PART_NONE;
    const char *app_id = window_app_id(window);
    if (app_id && remember)
        places_remember(app_id, &window->box);
    wlr_log(WLR_DEBUG, "livia: unmapped %s", app_id ? app_id : "?");
    wlr_scene_node_set_enabled(&window->tree->node, false);
    if (livia.grab.mode == GRAB_SPLIT || livia.grab.mode == GRAB_SWAP)
        input_grab_end();
    toplevels_remove(window);
    split_detach(window);
    window_layout(); /* The tiles close up. */
    if (focused)
        focus_top(window); /* To the one focused before it. */
    input_pointer_focus(0);
    protocols_idle_check();
    workspaces_changed();
}

static void window_unmap(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, unmap);
    window_hide(window, !window->toplevel->parent);
}

/* A new size committed, width by height without the title bar. Floating,
   the box takes it; resized from the left or top, the opposite edge stays. */
void window_committed(struct window *window, int width, int height)
{
    if (!window->maximized && !window->fullscreen && !window->snap && !window_tiled(window)) {
        height += window_box_title(window);
        if (livia.grab.mode == GRAB_RESIZE && livia.grab.window == window) {
            if (livia.grab.edges & WLR_EDGE_LEFT)
                window->box.x = livia.grab.box.x + livia.grab.box.width - width;
            if (livia.grab.edges & WLR_EDGE_TOP)
                window->box.y = livia.grab.box.y + livia.grab.box.height - height;
        }
        window->box.width = width, window->box.height = height;
    }
    window_position(window);
    decoration_update(window);
}

static void window_commit(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, commit);
    struct wlr_xdg_toplevel *toplevel = window->toplevel;
    if (toplevel->base->initial_commit) {
        wlr_xdg_toplevel_set_wm_capabilities(toplevel, WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE |
                                                           WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN |
                                                           WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE);
        /* A rule's title bar and size, before its first configure. */
        struct rule_result rule;
        config_rules(toplevel->app_id, toplevel->title, &rule);
        window->no_title_bar = rule.title_bar == false;
        decoration_configure(window);
        /* Its last size, when the app has a place; else 0 by 0, its own. */
        window->placed = toplevel->app_id && !toplevel->parent && places_find(toplevel->app_id, &window->box) &&
                         window->box.height > window_box_title(window);
        if (rule.width && !toplevel->parent)
            wlr_xdg_toplevel_set_size(toplevel, rule.width, rule.height);
        else if (window->placed)
            wlr_xdg_toplevel_set_size(toplevel, window->box.width, window->box.height - window_box_title(window));
        else
            wlr_xdg_toplevel_set_size(toplevel, 0, 0);
        return;
    }
    if (!window->mapped)
        return;
    /* Until it has caught up with leaving maximized, fullscreen or snapped,
       its size isn't its floating one. */
    if (toplevel->current.maximized || toplevel->current.fullscreen || toplevel->current.tiled) {
        window_position(window);
        decoration_update(window);
        return;
    }
    window_committed(window, toplevel->base->geometry.width, toplevel->base->geometry.height);
}

static void window_request_minimize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_minimize);
    if (window->mapped)
        window_set_minimized(window, true);
}

void window_title_changed(struct window *window)
{
    window->drawn.stale = true;
    decoration_update(window);
    workspaces_changed();
}

static void window_set_title(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, set_title);
    window_title_changed(window);
}

static void window_request_maximize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_maximize);
    if (window->mapped)
        window_set_maximized(window, window->toplevel->requested.maximized);
    else if (window->toplevel->base->initialized)
        wlr_xdg_surface_schedule_configure(window->toplevel->base); /* Applied when it maps. */
}

static void window_request_fullscreen(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_fullscreen);
    if (window->mapped)
        window_set_fullscreen(window, window->toplevel->requested.fullscreen);
    else if (window->toplevel->base->initialized)
        wlr_xdg_surface_schedule_configure(window->toplevel->base);
}

/* An app's own title bar asking to be dragged, with the press's serial. */
static bool request_valid(struct window *window, uint32_t serial)
{
    return window->mapped && wlr_seat_validate_pointer_grab_serial(livia.seat, window_wlr_surface(window), serial);
}

static void window_request_move(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_move);
    struct wlr_xdg_toplevel_move_event *event = data;
    if (request_valid(window, event->serial))
        input_grab(window, GRAB_MOVE, 0, false);
}

static void window_request_resize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_resize);
    struct wlr_xdg_toplevel_resize_event *event = data;
    if (request_valid(window, event->serial))
        input_grab(window, GRAB_RESIZE, event->edges, false);
}

/* Gone: nothing points at it any more. Its own listeners are removed by
   the caller. */
void window_free(struct window *window)
{
    if (livia.grab.window == window)
        input_grab_end();
    if (livia.hover == window)
        livia.hover = NULL;
    if (livia.press.window == window)
        livia.press.window = NULL;
    if (livia.title_click.window == window)
        livia.title_click.window = NULL;
    if (livia.focused == window)
        livia.focused = NULL;
    decoration_forget(window);
    wlr_scene_node_destroy(&window->tree->node);
    wl_list_remove(&window->link);
    free(window);
}

static void window_destroy(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, destroy);
    wl_list_remove(&window->request_minimize.link);
    wl_list_remove(&window->set_title.link);
    wl_list_remove(&window->map.link);
    wl_list_remove(&window->unmap.link);
    wl_list_remove(&window->commit.link);
    wl_list_remove(&window->destroy.link);
    wl_list_remove(&window->request_move.link);
    wl_list_remove(&window->request_resize.link);
    wl_list_remove(&window->request_maximize.link);
    wl_list_remove(&window->request_fullscreen.link);
    window_free(window);
}

#define LISTEN(signal, listener, function)                                                                             \
    do {                                                                                                               \
        (listener)->notify = (function);                                                                               \
        wl_signal_add((signal), (listener));                                                                           \
    } while (0)

void window_new_toplevel(struct wl_listener *listener, void *data)
{
    struct wlr_xdg_toplevel *toplevel = data;
    struct window *window = calloc(1, sizeof *window);
    if (!window) {
        wl_resource_post_no_memory(toplevel->resource);
        return;
    }
    window->toplevel = toplevel;
    window->tree = wlr_scene_tree_create(livia.layers[LAYER_NORMAL]);
    window->surface = window->tree ? wlr_scene_xdg_surface_create(window->tree, toplevel->base) : NULL;
    if (!window->surface) {
        if (window->tree)
            wlr_scene_node_destroy(&window->tree->node);
        free(window);
        wl_resource_post_no_memory(toplevel->resource);
        return;
    }
    window->tree->node.data = window->surface->node.data = window;
    wlr_scene_node_set_enabled(&window->tree->node, false);
    toplevel->base->data = window->surface; /* Its popups' parent. */
    wl_list_insert(livia.windows.prev, &window->link);
    LISTEN(&toplevel->base->surface->events.map, &window->map, window_map);
    LISTEN(&toplevel->base->surface->events.unmap, &window->unmap, window_unmap);
    LISTEN(&toplevel->base->surface->events.commit, &window->commit, window_commit);
    LISTEN(&toplevel->events.destroy, &window->destroy, window_destroy);
    LISTEN(&toplevel->events.request_move, &window->request_move, window_request_move);
    LISTEN(&toplevel->events.request_resize, &window->request_resize, window_request_resize);
    LISTEN(&toplevel->events.request_maximize, &window->request_maximize, window_request_maximize);
    LISTEN(&toplevel->events.request_fullscreen, &window->request_fullscreen, window_request_fullscreen);
    LISTEN(&toplevel->events.request_minimize, &window->request_minimize, window_request_minimize);
    LISTEN(&toplevel->events.set_title, &window->set_title, window_set_title);
}

/* Popups */

/* Kept on its window's output, in the window's coordinates. */
static void popup_unconstrain(struct wlr_xdg_popup *popup)
{
    struct wlr_xdg_surface *root = popup->base;
    while (root->role == WLR_XDG_SURFACE_ROLE_POPUP) {
        struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(root->popup->parent);
        if (!parent) {
            /* A layer surface's (callia's menus): kept on its output. */
            struct wlr_box box;
            if (root == popup->base && layer_popup_box(root->popup->parent, &box))
                wlr_xdg_popup_unconstrain_from_box(popup, &box);
            return;
        }
        root = parent;
    }
    struct window *window = root->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL ? window_from_toplevel(root->toplevel) : NULL;
    struct wlr_output *output = window ? window_output(window) : NULL;
    if (!output)
        return;
    struct wlr_box box;
    int x, y; /* The toplevel surface's origin. */
    wlr_output_layout_get_box(livia.layout, output, &box);
    wlr_scene_node_coords(&window->surface->node, &x, &y);
    box.x -= x;
    box.y -= y;
    wlr_xdg_popup_unconstrain_from_box(popup, &box);
}

/* The tree its parent's popups go in: a window's, or a layer surface's. */
static struct wlr_scene_tree *popup_parent_tree(struct wlr_xdg_popup *xdg)
{
    if (!xdg->parent)
        return NULL;
    struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(xdg->parent);
    return parent ? parent->data : layer_popup_parent(xdg->parent);
}

static void popup_commit(struct wl_listener *listener, void *data)
{
    struct popup *popup = wl_container_of(listener, popup, commit);
    if (!popup->xdg->base->initial_commit)
        return;
    if (!popup->xdg->base->data) {
        /* A layer surface's popup has its parent only now: get_popup on the
           layer surface comes after xdg_surface.get_popup. */
        struct wlr_scene_tree *tree = popup_parent_tree(popup->xdg);
        if (!tree) {
            wlr_xdg_popup_destroy(popup->xdg);
            return;
        }
        popup->xdg->base->data = wlr_scene_xdg_surface_create(tree, popup->xdg->base);
    }
    popup_unconstrain(popup->xdg);
    wlr_xdg_surface_schedule_configure(popup->xdg->base);
}

/* Moved (a menu that grew or shrank asks again): kept on its output again,
   flipped or slid as it was when it opened. */
static void popup_reposition(struct wl_listener *listener, void *data)
{
    struct popup *popup = wl_container_of(listener, popup, reposition);
    popup_unconstrain(popup->xdg);
}

static void popup_destroy(struct wl_listener *listener, void *data)
{
    struct popup *popup = wl_container_of(listener, popup, destroy);
    wl_list_remove(&popup->commit.link);
    wl_list_remove(&popup->destroy.link);
    wl_list_remove(&popup->reposition.link);
    free(popup);
}

void window_new_popup(struct wl_listener *listener, void *data)
{
    struct wlr_xdg_popup *xdg = data;
    /* Without a parent yet it may be a layer surface's, given one before its
       first commit; destroying it now would leave that request a dead popup. */
    struct wlr_scene_tree *parent_tree = popup_parent_tree(xdg);
    if (xdg->parent && !parent_tree) {
        /* A parent without a tree yet. */
        wlr_xdg_popup_destroy(xdg);
        return;
    }
    struct popup *popup = calloc(1, sizeof *popup);
    if (!popup) {
        wlr_xdg_popup_destroy(xdg);
        return;
    }
    popup->xdg = xdg;
    xdg->base->data = parent_tree ? wlr_scene_xdg_surface_create(parent_tree, xdg->base) : NULL;
    LISTEN(&xdg->base->surface->events.commit, &popup->commit, popup_commit);
    LISTEN(&xdg->events.destroy, &popup->destroy, popup_destroy);
    LISTEN(&xdg->events.reposition, &popup->reposition, popup_reposition);
}
