/* X11 windows through XWayland, started only when the first X11 client
   connects. Managed windows are livia's windows like any other: placed,
   focused, snapped and given a title bar when they leave decorations to the
   window manager. Override-redirect ones (menus, tooltips, drop-downs) go
   where X puts them, over the windows. */
#define _GNU_SOURCE
#include "livia.h"

#include <stdio.h>
#include <stdlib.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <wlr/xcursor.h>
#include <wlr/xwayland/xwayland.h>

#define LISTEN(signal, listener, handler) ((listener)->notify = (handler), wl_signal_add((signal), (listener)))

static struct {
    struct wlr_xwayland *xwayland;
    struct wl_listener ready, new_surface;
} x;

/* Managed windows */

/* Decorations left to the window manager, and not a splash screen. */
static bool wants_title_bar(struct wlr_xwayland_surface *xsurface)
{
    return xsurface->decorations == WLR_XWAYLAND_SURFACE_DECORATIONS_ALL &&
           !wlr_xwayland_surface_has_window_type(xsurface, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_SPLASH);
}

/* The output a rectangle covers exactly, or NULL. */
static struct wlr_output *covered_output(int left, int top, int width, int height)
{
    struct wlr_output *output = output_at(left + width / 2.0, top + height / 2.0);
    struct wlr_box box = {0};
    if (output)
        wlr_output_layout_get_box(livia.layout, output, &box);
    return output && box.x == left && box.y == top && box.width == width && box.height == height ? output : NULL;
}

/* Fullscreen the old way: a window without decorations covering a whole
   output, never asking for _NET_WM_STATE_FULLSCREEN (ETS2's xlib backend,
   older games). It's fullscreen as if it had asked, over the bar; its box
   stays its floating one, moved onto that output. */
static bool x_legacy_fullscreen(struct window *window, int left, int top, int width, int height)
{
    struct wlr_output *output;
    if (window->decorated || window->fullscreen || window->xsurface->parent ||
        !(output = covered_output(left, top, width, height)))
        return false;
    struct wlr_box area;
    wlr_output_layout_get_box(livia.layout, output, &area);
    if (output_at(window->box.x + window->box.width / 2.0, window->box.y + window->box.height / 2.0) != output) {
        window->box.x = area.x + (area.width - window->box.width) / 2;
        window->box.y = area.y + (area.height - window->box.height) / 2;
    }
    window_set_fullscreen(window, true);
    window->legacy_fullscreen = true;
    window_arrange(window);
    return true;
}

static void x_map(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, map);
    struct wlr_xwayland_surface *xsurface = window->xsurface;
    window->decorated = wants_title_bar(xsurface);
    /* Over the tiles: dialogs, splash screens, utility windows, and those of
       one size only. */
    xcb_size_hints_t *hints = xsurface->size_hints;
    static const enum wlr_xwayland_net_wm_window_type floating_types[] = {
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DIALOG, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_SPLASH,
        WLR_XWAYLAND_NET_WM_WINDOW_TYPE_UTILITY, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_TOOLBAR,
    };
    window->floating = xsurface->modal || (hints && hints->min_width > 0 && hints->min_width == hints->max_width &&
                                           hints->min_height == hints->max_height);
    for (size_t i = 0; i < sizeof floating_types / sizeof *floating_types; ++i)
        window->floating |= wlr_xwayland_surface_has_window_type(xsurface, floating_types[i]);
    struct window *parent = xsurface->parent ? xsurface->parent->data : NULL;
    int width = xsurface->width, height = xsurface->height;
    /* Its last place, when the app has one; X11 apps don't ask for a size
       before mapping, so it's given now. */
    window->placed = !parent && !window->mapped_before && xsurface->class &&
                     places_find(xsurface->class, &window->box) && window->box.height > window_box_title(window);
    window->mapped_before = true;
    if (window->placed)
        width = window->box.width, height = window->box.height - window_box_title(window);
    window_show(window, parent, width, height, xsurface->maximized_vert && xsurface->maximized_horz,
                xsurface->fullscreen);
    if (!window->placed)
        x_legacy_fullscreen(window, xsurface->x, xsurface->y, xsurface->width, xsurface->height);
}

static void x_unmap(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, unmap);
    window_hide(window, !window->xsurface->parent);
}

static void x_commit(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, commit);
    struct wlr_xwayland_surface *xs = window->xsurface;
    struct wlr_surface *surface = xs->surface;
    if (window->mapped)
        window_committed(window, surface->current.width, surface->current.height);
    /* Drawn at the size it was sent while resized: the one wanted since. */
    if (window->resize_waiting && surface->current.width == xs->width && surface->current.height == xs->height) {
        window->resize_waiting = false;
        if (window->resize_want_width != xs->width || window->resize_want_height != xs->height)
            window_resize(window, window->resize_want_width, window->resize_want_height);
    }
}

static void x_associate(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, associate);
    struct wlr_surface *surface = window->xsurface->surface;
    window->surface = wlr_scene_subsurface_tree_create(window->tree, surface);
    if (window->surface)
        window->surface->node.data = window;
    LISTEN(&surface->events.map, &window->map, x_map);
    LISTEN(&surface->events.unmap, &window->unmap, x_unmap);
    LISTEN(&surface->events.commit, &window->commit, x_commit);
}

static void x_dissociate(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, dissociate);
    wl_list_remove(&window->map.link);
    wl_list_remove(&window->unmap.link);
    wl_list_remove(&window->commit.link);
    /* Its scene tree goes with the surface, or with the window's. */
    window->surface = NULL;
}

/* An X11 app sizing or moving itself: floating, it may; maximized,
   fullscreen or snapped, it's told where it is again. */
static void x_request_configure(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_configure);
    struct wlr_xwayland_surface_configure_event *event = data;
    if (!window->mapped) {
        wlr_xwayland_surface_configure(window->xsurface, event->x, event->y, event->width, event->height);
        return;
    }
    /* Not a window shown filling its output already (maximized, snapped or
       tiled with no bar), asking for where it is. */
    struct wlr_xwayland_surface *shown = window->xsurface;
    bool where_it_is = event->x == shown->x && event->y == shown->y && event->width == shown->width &&
                       event->height == shown->height;
    if (!(where_it_is && (window->maximized || window->snap || window_tiled(window))) &&
        x_legacy_fullscreen(window, event->x, event->y, event->width, event->height))
        return;
    if (window->legacy_fullscreen && !covered_output(event->x, event->y, event->width, event->height)) {
        /* Windowed again, the old way too: where and how big it asks. */
        int title = window_box_title(window);
        window->box = (struct wlr_box){event->x, event->y - title, event->width, event->height + title};
        window_set_fullscreen(window, false);
        return;
    }
    if (window->maximized || window->fullscreen || window->snap) {
        /* A size other than the one it's shown at is the one it wants once
           let go: a game going windowed asks for it before it leaves
           fullscreen. The box keeps its centre, so its output. */
        struct wlr_xwayland_surface *xs = window->xsurface;
        if (event->width != xs->width || event->height != xs->height) {
            int title = window_box_title(window), cx = window->box.x + window->box.width / 2,
                cy = window->box.y + window->box.height / 2;
            window->box.width = event->width, window->box.height = event->height + title;
            window->box.x = cx - window->box.width / 2, window->box.y = cy - window->box.height / 2;
        }
        window_arrange(window);
        return;
    }
    if (window_tiled(window)) {
        window_arrange(window); /* Tiled, it's told its tile again. */
        return;
    }
    int title = window_box_title(window);
    window->box = (struct wlr_box){event->x, event->y - title, event->width, event->height + title};
    window_arrange(window);
}

/* X11 has no tokens: an app may bring its own windows forward while it has
   the focus (a dialog, another of its windows); from the background (Steam,
   a download done) it only asks for attention. */
static void x_request_activate(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_activate);
    struct window *focused = window_focused();
    if (!window->mapped || livia.locked)
        return;
    if (focused && focused->xsurface && focused->xsurface->pid == window->xsurface->pid)
        window_activate(window);
    else
        window_set_urgent(window, true);
}

static void x_request_move(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_move);
    if (window->mapped)
        input_grab(window, GRAB_MOVE, 0, false);
}

static void x_request_resize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_resize);
    struct wlr_xwayland_resize_event *event = data;
    if (window->mapped)
        input_grab(window, GRAB_RESIZE, event->edges, false);
}

static void x_request_maximize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_maximize);
    if (window->mapped)
        window_set_maximized(window, window->xsurface->maximized_vert && window->xsurface->maximized_horz);
}

static void x_request_fullscreen(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_fullscreen);
    if (window->mapped)
        window_set_fullscreen(window, window->xsurface->fullscreen);
}

static void x_request_minimize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, request_minimize);
    struct wlr_xwayland_minimize_event *event = data;
    if (window->mapped)
        window_set_minimized(window, event->minimize);
}

static void x_set_title(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, set_title);
    window_title_changed(window);
}

static void x_set_decorations(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, set_decorations);
    bool decorated = wants_title_bar(window->xsurface);
    if (decorated == window->decorated)
        return;
    /* The window keeps its size; the frame grows or shrinks by the bar. */
    window->box.height += decorated ? TITLE_HEIGHT : -TITLE_HEIGHT;
    window->decorated = decorated;
    /* Decorations back on a window fullscreen the old way: windowed. */
    if (decorated && window->legacy_fullscreen) {
        window_set_fullscreen(window, false);
        return;
    }
    struct wlr_xwayland_surface *xs = window->xsurface;
    if (!decorated && x_legacy_fullscreen(window, xs->x, xs->y, xs->width, xs->height))
        return;
    window_arrange(window);
}

static void x_destroy(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, destroy);
    if (window->xsurface->surface)
        x_dissociate(&window->dissociate, NULL);
    struct wl_listener *listeners[] = {
        &window->destroy, &window->associate, &window->dissociate, &window->request_configure,
        &window->request_activate, &window->request_move, &window->request_resize, &window->request_maximize,
        &window->request_fullscreen, &window->request_minimize, &window->set_title, &window->set_decorations,
    };
    for (size_t i = 0; i < sizeof listeners / sizeof *listeners; ++i)
        wl_list_remove(&listeners[i]->link);
    window->xsurface->data = NULL;
    window_free(window);
}

static void new_window(struct wlr_xwayland_surface *xsurface)
{
    struct window *window = calloc(1, sizeof *window);
    if (!window)
        return;
    window->xsurface = xsurface;
    window->tree = wlr_scene_tree_create(livia.layers[LAYER_NORMAL]);
    if (!window->tree) {
        free(window);
        return;
    }
    window->tree->node.data = window;
    wlr_scene_node_set_enabled(&window->tree->node, false);
    xsurface->data = window;
    wl_list_insert(livia.windows.prev, &window->link);
    LISTEN(&xsurface->events.destroy, &window->destroy, x_destroy);
    LISTEN(&xsurface->events.associate, &window->associate, x_associate);
    LISTEN(&xsurface->events.dissociate, &window->dissociate, x_dissociate);
    LISTEN(&xsurface->events.request_configure, &window->request_configure, x_request_configure);
    LISTEN(&xsurface->events.request_activate, &window->request_activate, x_request_activate);
    LISTEN(&xsurface->events.request_move, &window->request_move, x_request_move);
    LISTEN(&xsurface->events.request_resize, &window->request_resize, x_request_resize);
    LISTEN(&xsurface->events.request_maximize, &window->request_maximize, x_request_maximize);
    LISTEN(&xsurface->events.request_fullscreen, &window->request_fullscreen, x_request_fullscreen);
    LISTEN(&xsurface->events.request_minimize, &window->request_minimize, x_request_minimize);
    LISTEN(&xsurface->events.set_title, &window->set_title, x_set_title);
    LISTEN(&xsurface->events.set_decorations, &window->set_decorations, x_set_decorations);
}

/* Override-redirect surfaces: menus, tooltips, drop-downs */

struct unmanaged {
    struct wlr_xwayland_surface *xsurface;
    struct wlr_scene_tree *tree; /* While mapped. */
    struct wl_listener associate, dissociate, map, unmap, set_geometry, destroy;
};

static void unmanaged_map(struct wl_listener *listener, void *data)
{
    struct unmanaged *u = wl_container_of(listener, u, map);
    /* Over the windows, fullscreen ones too, and under the overlay. */
    u->tree = wlr_scene_subsurface_tree_create(livia.layers[LAYER_FULLSCREEN], u->xsurface->surface);
    if (!u->tree)
        return;
    wlr_scene_node_set_position(&u->tree->node, u->xsurface->x, u->xsurface->y);
    if (wlr_xwayland_surface_override_redirect_wants_focus(u->xsurface) && !livia.locked)
        input_keyboard_enter(u->xsurface->surface);
    input_pointer_focus(0);
}

static void unmanaged_unmap(struct wl_listener *listener, void *data)
{
    struct unmanaged *u = wl_container_of(listener, u, unmap);
    if (u->tree)
        wlr_scene_node_destroy(&u->tree->node);
    u->tree = NULL;
    /* The keyboard back to the window that had it. */
    if (livia.seat->keyboard_state.focused_surface == u->xsurface->surface && !livia.locked) {
        struct window *focused = window_focused();
        input_keyboard_enter(focused && focused->mapped ? window_wlr_surface(focused) : NULL);
    }
    input_pointer_focus(0);
}

static void unmanaged_set_geometry(struct wl_listener *listener, void *data)
{
    struct unmanaged *u = wl_container_of(listener, u, set_geometry);
    if (u->tree)
        wlr_scene_node_set_position(&u->tree->node, u->xsurface->x, u->xsurface->y);
}

static void unmanaged_associate(struct wl_listener *listener, void *data)
{
    struct unmanaged *u = wl_container_of(listener, u, associate);
    LISTEN(&u->xsurface->surface->events.map, &u->map, unmanaged_map);
    LISTEN(&u->xsurface->surface->events.unmap, &u->unmap, unmanaged_unmap);
}

static void unmanaged_dissociate(struct wl_listener *listener, void *data)
{
    struct unmanaged *u = wl_container_of(listener, u, dissociate);
    wl_list_remove(&u->map.link);
    wl_list_remove(&u->unmap.link);
}

static void unmanaged_destroy(struct wl_listener *listener, void *data)
{
    struct unmanaged *u = wl_container_of(listener, u, destroy);
    if (u->xsurface->surface)
        unmanaged_dissociate(&u->dissociate, NULL);
    if (u->tree)
        wlr_scene_node_destroy(&u->tree->node);
    wl_list_remove(&u->associate.link);
    wl_list_remove(&u->dissociate.link);
    wl_list_remove(&u->set_geometry.link);
    wl_list_remove(&u->destroy.link);
    free(u);
}

static void new_unmanaged(struct wlr_xwayland_surface *xsurface)
{
    struct unmanaged *u = calloc(1, sizeof *u);
    if (!u)
        return;
    u->xsurface = xsurface;
    LISTEN(&xsurface->events.associate, &u->associate, unmanaged_associate);
    LISTEN(&xsurface->events.dissociate, &u->dissociate, unmanaged_dissociate);
    LISTEN(&xsurface->events.set_geometry, &u->set_geometry, unmanaged_set_geometry);
    LISTEN(&xsurface->events.destroy, &u->destroy, unmanaged_destroy);
}

/* XWayland */

static void new_surface(struct wl_listener *listener, void *data)
{
    struct wlr_xwayland_surface *xsurface = data;
    if (xsurface->override_redirect)
        new_unmanaged(xsurface);
    else
        new_window(xsurface);
}

/* The cursor X shows over its own root: the theme's, again when it changes. */
void xwayland_cursor(void)
{
    if (!x.xwayland || !x.xwayland->server || !livia.cursor_manager)
        return;
    struct wlr_xcursor *xcursor = wlr_xcursor_manager_get_xcursor(livia.cursor_manager, "default", 1);
    if (xcursor)
        wlr_xwayland_set_cursor(x.xwayland, wlr_xcursor_image_get_buffer(xcursor->images[0]),
                                (int32_t)xcursor->images[0]->hotspot_x, (int32_t)xcursor->images[0]->hotspot_y);
}

/* Started: the seat, and the cursor X shows over its own root. */
static void ready(struct wl_listener *listener, void *data)
{
    wlr_xwayland_set_seat(x.xwayland, livia.seat);
    xwayland_cursor();
    wlr_log(WLR_DEBUG, "livia: XWayland ready on %s", x.xwayland->display_name);
}

/* Lazy: only a socket until an X11 client connects. No XWayland is no X11
   apps, not a failure. */
bool xwayland_setup(void)
{
    x.xwayland = wlr_xwayland_create(livia.display, livia.compositor, true);
    if (!x.xwayland) {
        wlr_log(WLR_ERROR, "livia: %s", "no XWayland; X11 apps won't open");
        unsetenv("DISPLAY");
        return true;
    }
    LISTEN(&x.xwayland->events.ready, &x.ready, ready);
    LISTEN(&x.xwayland->events.new_surface, &x.new_surface, new_surface);
    setenv("DISPLAY", x.xwayland->display_name, true);
    fprintf(stderr, "livia: X11 apps on %s\n", x.xwayland->display_name);
    return true;
}

void xwayland_finish(void)
{
    if (!x.xwayland)
        return;
    wl_list_remove(&x.ready.link);
    wl_list_remove(&x.new_surface.link);
    wlr_xwayland_destroy(x.xwayland);
    x.xwayland = NULL;
}
