/* xdg-shell windows and their popups: placement, focus and stacking. */
#include "livia.h"

#include <stdlib.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

struct popup {
    struct wlr_xdg_popup *xdg;
    struct wl_listener commit, destroy;
};

struct window *window_focused(void)
{
    struct wlr_surface *surface = livia.seat->keyboard_state.focused_surface;
    if (!surface)
        return NULL;
    struct wlr_xdg_toplevel *toplevel = wlr_xdg_toplevel_try_from_wlr_surface(surface);
    if (!toplevel || !toplevel->base->data)
        return NULL;
    return ((struct wlr_scene_tree *)toplevel->base->data)->node.data;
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

/* The output under the pointer, or the first one. */
static struct wlr_output *output_for_new_window(void)
{
    struct wlr_output *output = wlr_output_layout_output_at(livia.layout, livia.cursor->x, livia.cursor->y);
    if (output)
        return output;
    struct output *first;
    wl_list_for_each(first, &livia.outputs, link) return first->wlr_output;
    return NULL;
}

/* Centred on the output under the pointer, kept on it when it's too big. */
static void window_place(struct window *window)
{
    struct wlr_output *output = output_for_new_window();
    struct wlr_box area = {0}, geometry = window->toplevel->base->geometry;
    if (output)
        wlr_output_layout_get_box(livia.layout, output, &area);
    int x = area.x + (area.width - geometry.width) / 2, y = area.y + (area.height - geometry.height) / 2;
    if (x < area.x)
        x = area.x;
    if (y < area.y)
        y = area.y;
    /* The scene places the surface's origin; its geometry may start inside it (shadows). */
    wlr_scene_node_set_position(&window->tree->node, x - geometry.x, y - geometry.y);
}

static void window_map(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, map);
    window->mapped = true;
    wlr_scene_node_set_enabled(&window->tree->node, true);
    window_place(window);
    wlr_log(WLR_DEBUG, "livia: mapped %s (%s), %dx%d", window->toplevel->app_id ? window->toplevel->app_id : "?",
            window->toplevel->title ? window->toplevel->title : "", window->toplevel->base->geometry.width,
            window->toplevel->base->geometry.height);
    window_focus(window);
    input_pointer_focus(0);
}

static void window_unmap(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, unmap);
    bool focused = window_focused() == window;
    window->mapped = false;
    wlr_log(WLR_DEBUG, "livia: unmapped %s", window->toplevel->app_id ? window->toplevel->app_id : "?");
    wlr_scene_node_set_enabled(&window->tree->node, false);
    if (focused) {
        /* To the one focused before it. */
        struct window *next = NULL, *other;
        wl_list_for_each(other, &livia.windows, link) {
            if (other != window && other->mapped) {
                next = other;
                break;
            }
        }
        window_focus(next);
    }
    input_pointer_focus(0);
}

static void window_commit(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, commit);
    if (window->toplevel->base->initial_commit) {
        /* 0 by 0: the window picks its own size. */
        wlr_xdg_toplevel_set_wm_capabilities(window->toplevel, 0);
        wlr_xdg_toplevel_set_size(window->toplevel, 0, 0);
    }
}

/* Moving, resizing, maximize and fullscreen come in 0.2. Until then a request
   gets a configure that changes nothing, as xdg-shell asks. */
static void window_request_ignored(struct window *window)
{
    if (window->toplevel->base->initialized)
        wlr_xdg_surface_schedule_configure(window->toplevel->base);
}

static void window_request_maximize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_maximize);
    window_request_ignored(window);
}

static void window_request_fullscreen(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_fullscreen);
    window_request_ignored(window);
}

static void window_request_nothing(struct wl_listener *listener, void *data)
{
}

static void window_destroy(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, destroy);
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

void window_new_toplevel(struct wl_listener *listener, void *data)
{
    struct wlr_xdg_toplevel *toplevel = data;
    struct window *window = calloc(1, sizeof *window);
    if (!window) {
        wl_resource_post_no_memory(toplevel->resource);
        return;
    }
    window->toplevel = toplevel;
    window->tree = wlr_scene_xdg_surface_create(&livia.scene->tree, toplevel->base);
    window->tree->node.data = window;
    wlr_scene_node_set_enabled(&window->tree->node, false);
    toplevel->base->data = window->tree; /* Its popups' parent. */
    wl_list_insert(livia.windows.prev, &window->link);

    window->map.notify = window_map;
    wl_signal_add(&toplevel->base->surface->events.map, &window->map);
    window->unmap.notify = window_unmap;
    wl_signal_add(&toplevel->base->surface->events.unmap, &window->unmap);
    window->commit.notify = window_commit;
    wl_signal_add(&toplevel->base->surface->events.commit, &window->commit);
    window->destroy.notify = window_destroy;
    wl_signal_add(&toplevel->events.destroy, &window->destroy);
    window->request_move.notify = window_request_nothing;
    wl_signal_add(&toplevel->events.request_move, &window->request_move);
    window->request_resize.notify = window_request_nothing;
    wl_signal_add(&toplevel->events.request_resize, &window->request_resize);
    window->request_maximize.notify = window_request_maximize;
    wl_signal_add(&toplevel->events.request_maximize, &window->request_maximize);
    window->request_fullscreen.notify = window_request_fullscreen;
    wl_signal_add(&toplevel->events.request_fullscreen, &window->request_fullscreen);
}

/* Popups */

/* Kept on the output its window is on, in the window's coordinates. */
static void popup_unconstrain(struct wlr_xdg_popup *popup)
{
    struct wlr_xdg_surface *root = popup->base;
    while (root->role == WLR_XDG_SURFACE_ROLE_POPUP) {
        struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(root->popup->parent);
        if (!parent)
            return;
        root = parent;
    }
    if (root->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL || !root->data)
        return;
    struct wlr_scene_tree *tree = root->data;
    int x = tree->node.x + root->geometry.x, y = tree->node.y + root->geometry.y;
    struct wlr_output *output = wlr_output_layout_output_at(livia.layout, x + root->geometry.width / 2.0,
                                                            y + root->geometry.height / 2.0);
    if (!output)
        output = wlr_output_layout_output_at(livia.layout, livia.cursor->x, livia.cursor->y);
    if (!output)
        return;
    struct wlr_box box;
    wlr_output_layout_get_box(livia.layout, output, &box);
    box.x -= tree->node.x;
    box.y -= tree->node.y;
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
    popup->commit.notify = popup_commit;
    wl_signal_add(&xdg->base->surface->events.commit, &popup->commit);
    popup->destroy.notify = popup_destroy;
    wl_signal_add(&xdg->events.destroy, &popup->destroy);
}
