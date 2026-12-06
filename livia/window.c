/* xdg-shell windows and their popups: placement, focus, stacking, maximize
   and fullscreen, tags, always on top and sticky. */
#include "livia.h"

#include <stdlib.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>

struct popup {
    struct wlr_xdg_popup *xdg;
    struct wl_listener commit, destroy;
};

static struct window *window_from_toplevel(struct wlr_xdg_toplevel *toplevel)
{
    if (!toplevel || !toplevel->base->data)
        return NULL;
    return ((struct wlr_scene_tree *)toplevel->base->data)->node.data;
}

struct window *window_focused(void)
{
    struct wlr_surface *surface = livia.seat->keyboard_state.focused_surface;
    return surface ? window_from_toplevel(wlr_xdg_toplevel_try_from_wlr_surface(surface)) : NULL;
}

static bool window_visible(const struct window *window)
{
    return window->mapped && (window->sticky || (window->tags & livia.tags));
}

/* Raise it, activate it and give it the keyboard; NULL takes focus away. */
void window_focus(struct window *window)
{
    struct window *previous = window_focused();
    if (window) {
        wlr_scene_node_raise_to_top(&window->tree->node);
        wl_list_remove(&window->link);
        wl_list_insert(&livia.windows, &window->link);
    }
    if (previous == window)
        return;
    if (previous && previous->mapped) /* One being unmapped gets no more configures. */
        wlr_xdg_toplevel_set_activated(previous->toplevel, false);
    if (!window) {
        wlr_seat_keyboard_notify_clear_focus(livia.seat);
        return;
    }
    wlr_xdg_toplevel_set_activated(window->toplevel, true);
    struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(livia.seat);
    if (keyboard)
        wlr_seat_keyboard_notify_enter(livia.seat, window->toplevel->base->surface, keyboard->keycodes,
                                       keyboard->num_keycodes, &keyboard->modifiers);
    else
        wlr_seat_keyboard_notify_enter(livia.seat, window->toplevel->base->surface, NULL, 0, NULL);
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
struct window *window_at(double lx, double ly, struct wlr_surface **surface, double *sx, double *sy)
{
    *surface = NULL;
    struct wlr_scene_node *node = wlr_scene_node_at(&livia.scene->tree.node, lx, ly, sx, sy);
    if (!node || node->type != WLR_SCENE_NODE_BUFFER)
        return NULL;
    struct wlr_scene_surface *scene_surface = wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
    if (!scene_surface)
        return NULL;
    *surface = scene_surface->surface;
    for (struct wlr_scene_tree *tree = node->parent; tree; tree = tree->node.parent) {
        if (tree->node.data)
            return tree->node.data;
    }
    return NULL;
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

/* Where it's shown: its output when fullscreen or maximized, else its box. */
static struct wlr_box window_target(const struct window *window)
{
    struct wlr_box area = {0};
    struct wlr_output *output = window->maximized || window->fullscreen ? window_output(window) : NULL;
    if (!output)
        return window->box;
    wlr_output_layout_get_box(livia.layout, output, &area);
    return area;
}

/* The scene places the surface's origin; its geometry may start inside it (shadows). */
void window_position(struct window *window)
{
    struct wlr_box target = window_target(window), geometry = window->toplevel->base->geometry;
    wlr_scene_node_set_position(&window->tree->node, target.x - geometry.x, target.y - geometry.y);
}

static void window_restack(struct window *window)
{
    enum layer layer = window->fullscreen ? LAYER_FULLSCREEN : window->on_top ? LAYER_ON_TOP : LAYER_NORMAL;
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
    wlr_xdg_toplevel_set_fullscreen(window->toplevel, window->fullscreen);
    wlr_xdg_toplevel_set_maximized(window->toplevel, window->maximized && !window->fullscreen);
    wlr_xdg_toplevel_set_size(window->toplevel, target.width, target.height);
    window_restack(window);
    window_position(window);
    wlr_scene_node_set_enabled(&window->tree->node, window_visible(window));
}

/* Dragging a maximized or fullscreen window: it goes back to its box under
   the pointer, which keeps its place across the window. */
void window_restore_under(struct window *window, double x, double y)
{
    if (!window->maximized && !window->fullscreen)
        return;
    struct wlr_box shown = window_target(window);
    double across = shown.width > 0 ? (x - shown.x) / shown.width : 0.5, down = y - shown.y;
    if (down > window->box.height / 2.0)
        down = window->box.height / 2.0;
    window->box.x = (int)(x - across * window->box.width);
    window->box.y = (int)(y - down);
    window->maximized = window->fullscreen = false;
    window_arrange(window);
}

void window_set_maximized(struct window *window, bool maximized)
{
    window->maximized = maximized;
    window_arrange(window);
}

void window_set_fullscreen(struct window *window, bool fullscreen)
{
    window->fullscreen = fullscreen;
    window_arrange(window);
}

void window_set_on_top(struct window *window, bool on_top)
{
    window->on_top = on_top;
    window_arrange(window);
}

void window_set_sticky(struct window *window, bool sticky)
{
    window->sticky = sticky;
    window_arrange(window);
    if (!window_visible(window) && window_focused() == window)
        focus_top(window);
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
    struct window *focused = window_focused();
    if (!focused || !window_visible(focused))
        focus_top(NULL);
    input_pointer_focus(0);
}

void window_tag(struct window *window, int tag)
{
    window->tags = 1u << tag;
    wlr_scene_node_set_enabled(&window->tree->node, window_visible(window));
    if (!window_visible(window) && window_focused() == window)
        focus_top(window);
    input_pointer_focus(0);
}

/* Directions: the nearest window whose centre is that way, sideways
   distance counting twice. */
static struct window *window_toward(const struct window *from, enum direction direction)
{
    double fx, fy;
    box_centre(&from->box, &fx, &fy);
    struct window *best = NULL, *window;
    double best_score = 0;
    wl_list_for_each(window, &livia.windows, link) {
        if (window == from || !window_visible(window))
            continue;
        double x, y;
        box_centre(&window->box, &x, &y);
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

/* Floating, a swap trades places and sizes. */
void window_swap_direction(enum direction direction)
{
    struct window *focused = window_focused(), *target = focused ? window_toward(focused, direction) : NULL;
    if (!target)
        return;
    struct wlr_box box = focused->box;
    focused->box = target->box;
    target->box = box;
    window_arrange(focused);
    window_arrange(target);
    input_pointer_focus(0);
}

/* Mapping */

/* Centred on the output under the pointer, kept on it when it's too big. */
static void place_centred(struct window *window, struct wlr_output *output)
{
    struct wlr_box area = {0};
    if (output)
        wlr_output_layout_get_box(livia.layout, output, &area);
    window->box.x = area.x + (area.width - window->box.width) / 2;
    window->box.y = area.y + (area.height - window->box.height) / 2;
    if (window->box.x < area.x)
        window->box.x = area.x;
    if (window->box.y < area.y)
        window->box.y = area.y;
}

static void window_map(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, map);
    struct wlr_xdg_toplevel *toplevel = window->toplevel;
    struct wlr_box geometry = toplevel->base->geometry;
    struct window *parent = window_from_toplevel(toplevel->parent);
    window->mapped = true;
    window->tags = parent ? parent->tags : livia.tags;
    window->box.width = geometry.width, window->box.height = geometry.height;
    double x, y;
    box_centre(&window->box, &x, &y);
    if (parent) {
        /* A dialog: over its parent. */
        double px, py;
        box_centre(&parent->box, &px, &py);
        window->box.x = (int)(px - geometry.width / 2.0), window->box.y = (int)(py - geometry.height / 2.0);
    } else if (!window->placed || !wlr_output_layout_contains_point(livia.layout, NULL, x, y)) {
        place_centred(window, output_at(livia.cursor->x, livia.cursor->y));
    }
    window->maximized = toplevel->requested.maximized;
    window->fullscreen = toplevel->requested.fullscreen;
    wlr_log(WLR_DEBUG, "livia: mapped %s (%s), %dx%d at %d,%d", toplevel->app_id ? toplevel->app_id : "?",
            toplevel->title ? toplevel->title : "", geometry.width, geometry.height, window->box.x, window->box.y);
    window_arrange(window);
    if (window_visible(window))
        window_focus(window);
    input_pointer_focus(0);
}

static void window_unmap(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, unmap);
    bool focused = window_focused() == window;
    if (livia.grab.window == window)
        input_grab_end();
    window->mapped = false;
    if (window->toplevel->app_id && !window->toplevel->parent)
        places_remember(window->toplevel->app_id, &window->box);
    wlr_log(WLR_DEBUG, "livia: unmapped %s", window->toplevel->app_id ? window->toplevel->app_id : "?");
    wlr_scene_node_set_enabled(&window->tree->node, false);
    if (focused)
        focus_top(window); /* To the one focused before it. */
    input_pointer_focus(0);
}

static void window_commit(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, commit);
    struct wlr_xdg_toplevel *toplevel = window->toplevel;
    if (toplevel->base->initial_commit) {
        wlr_xdg_toplevel_set_wm_capabilities(toplevel, WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE |
                                                           WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN);
        /* Its last size, when the app has a place; else 0 by 0, its own. */
        window->placed = toplevel->app_id && !toplevel->parent && places_find(toplevel->app_id, &window->box);
        if (window->placed)
            wlr_xdg_toplevel_set_size(toplevel, window->box.width, window->box.height);
        else
            wlr_xdg_toplevel_set_size(toplevel, 0, 0);
        return;
    }
    if (!window->mapped)
        return;
    /* Floating, the box takes the size the window chose. Resizing from the
       left or top, the opposite edge stays where it was. */
    if (!toplevel->current.maximized && !toplevel->current.fullscreen && !window->maximized && !window->fullscreen) {
        struct wlr_box geometry = toplevel->base->geometry;
        if (livia.grab.mode == GRAB_RESIZE && livia.grab.window == window) {
            if (livia.grab.edges & WLR_EDGE_LEFT)
                window->box.x = livia.grab.box.x + livia.grab.box.width - geometry.width;
            if (livia.grab.edges & WLR_EDGE_TOP)
                window->box.y = livia.grab.box.y + livia.grab.box.height - geometry.height;
        }
        window->box.width = geometry.width, window->box.height = geometry.height;
    }
    window_position(window);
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
    return window->mapped &&
           wlr_seat_validate_pointer_grab_serial(livia.seat, window->toplevel->base->surface, serial);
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

static void window_destroy(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, destroy);
    if (livia.grab.window == window)
        input_grab_end();
    wl_list_remove(&window->link);
    wl_list_remove(&window->map.link);
    wl_list_remove(&window->unmap.link);
    wl_list_remove(&window->commit.link);
    wl_list_remove(&window->destroy.link);
    wl_list_remove(&window->request_move.link);
    wl_list_remove(&window->request_resize.link);
    wl_list_remove(&window->request_maximize.link);
    wl_list_remove(&window->request_fullscreen.link);
    free(window);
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
    window->tree = wlr_scene_xdg_surface_create(livia.layers[LAYER_NORMAL], toplevel->base);
    window->tree->node.data = window;
    wlr_scene_node_set_enabled(&window->tree->node, false);
    toplevel->base->data = window->tree; /* Its popups' parent. */
    wl_list_insert(livia.windows.prev, &window->link);
    LISTEN(&toplevel->base->surface->events.map, &window->map, window_map);
    LISTEN(&toplevel->base->surface->events.unmap, &window->unmap, window_unmap);
    LISTEN(&toplevel->base->surface->events.commit, &window->commit, window_commit);
    LISTEN(&toplevel->events.destroy, &window->destroy, window_destroy);
    LISTEN(&toplevel->events.request_move, &window->request_move, window_request_move);
    LISTEN(&toplevel->events.request_resize, &window->request_resize, window_request_resize);
    LISTEN(&toplevel->events.request_maximize, &window->request_maximize, window_request_maximize);
    LISTEN(&toplevel->events.request_fullscreen, &window->request_fullscreen, window_request_fullscreen);
}

/* Popups */

/* Kept on its window's output, in the window's coordinates. */
static void popup_unconstrain(struct wlr_xdg_popup *popup)
{
    struct wlr_xdg_surface *root = popup->base;
    while (root->role == WLR_XDG_SURFACE_ROLE_POPUP) {
        struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(root->popup->parent);
        if (!parent)
            return;
        root = parent;
    }
    struct window *window = root->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL ? window_from_toplevel(root->toplevel) : NULL;
    struct wlr_output *output = window ? window_output(window) : NULL;
    if (!output)
        return;
    struct wlr_box box;
    wlr_output_layout_get_box(livia.layout, output, &box);
    box.x -= window->tree->node.x;
    box.y -= window->tree->node.y;
    wlr_xdg_popup_unconstrain_from_box(popup, &box);
}

static void popup_commit(struct wl_listener *listener, void *data)
{
    struct popup *popup = wl_container_of(listener, popup, commit);
    if (popup->xdg->base->initial_commit) {
        popup_unconstrain(popup->xdg);
        wlr_xdg_surface_schedule_configure(popup->xdg->base);
    }
}

static void popup_destroy(struct wl_listener *listener, void *data)
{
    struct popup *popup = wl_container_of(listener, popup, destroy);
    wl_list_remove(&popup->commit.link);
    wl_list_remove(&popup->destroy.link);
    free(popup);
}

void window_new_popup(struct wl_listener *listener, void *data)
{
    struct wlr_xdg_popup *xdg = data;
    struct wlr_xdg_surface *parent = xdg->parent ? wlr_xdg_surface_try_from_wlr_surface(xdg->parent) : NULL;
    if (!parent || !parent->data) {
        /* A layer surface's (0.5), or a parent without a tree yet. */
        wlr_xdg_popup_destroy(xdg);
        return;
    }
    struct popup *popup = calloc(1, sizeof *popup);
    if (!popup) {
        wlr_xdg_popup_destroy(xdg);
        return;
    }
    popup->xdg = xdg;
    xdg->base->data = wlr_scene_xdg_surface_create(parent->data, xdg->base);
    LISTEN(&xdg->base->surface->events.commit, &popup->commit, popup_commit);
    LISTEN(&xdg->events.destroy, &popup->destroy, popup_destroy);
}
