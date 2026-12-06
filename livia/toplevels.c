/* The window list, for callia's taskbar and anything else that shows one.

   wlr-foreign-toplevel-management-unstable-v1: every mapped window with its
   title, app ID, output and state (focused, minimized, maximized,
   fullscreen), and the requests to focus, minimize, restore, maximize,
   fullscreen and close it. ext-foreign-toplevel-list-v1 carries the same
   list, read only, for what needs no more.

   Urgency, which neither has, goes out through livia-mode-v1 (mode.c), the
   dwl IPC's tags and ext-workspace (workspaces.c). A window is urgent when
   it asks for focus without the user having just done something that
   should give it (xdg-activation without a fresh token, X11 asking from the
   background); focusing it clears that. */
#include "livia.h"

#include <string.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>

#define LISTEN(signal, listener, handler) ((listener)->notify = (handler), wl_signal_add((signal), (listener)))

static struct {
    struct wlr_foreign_toplevel_manager_v1 *manager;
    struct wlr_ext_foreign_toplevel_list_v1 *list;
} t;

bool toplevels_setup(void)
{
    t.manager = wlr_foreign_toplevel_manager_v1_create(livia.display);
    t.list = wlr_ext_foreign_toplevel_list_v1_create(livia.display, 1);
    return t.manager && t.list;
}

static bool same(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

static void request_maximize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, handle_maximize);
    struct wlr_foreign_toplevel_handle_v1_maximized_event *event = data;
    if (window->mapped && !livia.locked)
        window_set_maximized(window, event->maximized);
}

static void request_minimize(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, handle_minimize);
    struct wlr_foreign_toplevel_handle_v1_minimized_event *event = data;
    if (window->mapped && !livia.locked)
        window_set_minimized(window, event->minimized);
}

/* A click on its taskbar button: the user asked, so it comes forward. */
static void request_activate(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, handle_activate);
    if (window->mapped && !livia.locked)
        window_activate(window);
}

static void request_fullscreen(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, handle_fullscreen);
    struct wlr_foreign_toplevel_handle_v1_fullscreen_event *event = data;
    if (window->mapped && !livia.locked)
        window_set_fullscreen(window, event->fullscreen);
}

static void request_close(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, handle_close);
    if (window->mapped && !livia.locked)
        window_close(window);
}

/* Mapped: in the list. Its state follows at the next sync. */
void toplevels_add(struct window *window)
{
    if (window->handle || !t.manager)
        return;
    const char *title = window_title(window), *app_id = window_app_id(window);
    window->handle = wlr_foreign_toplevel_handle_v1_create(t.manager);
    if (window->handle) {
        LISTEN(&window->handle->events.request_maximize, &window->handle_maximize, request_maximize);
        LISTEN(&window->handle->events.request_minimize, &window->handle_minimize, request_minimize);
        LISTEN(&window->handle->events.request_activate, &window->handle_activate, request_activate);
        LISTEN(&window->handle->events.request_fullscreen, &window->handle_fullscreen, request_fullscreen);
        LISTEN(&window->handle->events.request_close, &window->handle_close, request_close);
        wlr_foreign_toplevel_handle_v1_set_title(window->handle, title ? title : "");
        wlr_foreign_toplevel_handle_v1_set_app_id(window->handle, app_id ? app_id : "");
    }
    struct wlr_ext_foreign_toplevel_handle_v1_state state = {.title = title ? title : "",
                                                              .app_id = app_id ? app_id : ""};
    window->ext_handle = wlr_ext_foreign_toplevel_handle_v1_create(t.list, &state);
    window->handle_output = NULL;
    toplevels_sync();
}

/* Unmapped: out of the list, and no longer urgent. */
void toplevels_remove(struct window *window)
{
    if (window->urgent) {
        window->urgent = false;
        workspaces_changed();
    }
    if (window->handle) {
        wl_list_remove(&window->handle_maximize.link);
        wl_list_remove(&window->handle_minimize.link);
        wl_list_remove(&window->handle_activate.link);
        wl_list_remove(&window->handle_fullscreen.link);
        wl_list_remove(&window->handle_close.link);
        wlr_foreign_toplevel_handle_v1_destroy(window->handle);
        window->handle = NULL;
    }
    if (window->ext_handle)
        wlr_ext_foreign_toplevel_handle_v1_destroy(window->ext_handle);
    window->ext_handle = NULL;
    window->handle_output = NULL;
}

/* An output gone: no handle is on it any more. */
void toplevels_output_gone(struct wlr_output *output)
{
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (window->handle_output == output)
            window->handle_output = NULL;
    }
}

/* Every handle brought up to date: called with the workspaces' status, once
   the event loop is idle after a change. wlroots sends only what changed. */
void toplevels_sync(void)
{
    struct window *focused = window_focused(), *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (!window->mapped || !window->handle)
            continue;
        struct wlr_foreign_toplevel_handle_v1 *handle = window->handle;
        const char *title = window_title(window), *app_id = window_app_id(window);
        bool renamed = false;
        if (!same(handle->title, title)) {
            wlr_foreign_toplevel_handle_v1_set_title(handle, title ? title : "");
            renamed = true;
        }
        if (!same(handle->app_id, app_id)) {
            wlr_foreign_toplevel_handle_v1_set_app_id(handle, app_id ? app_id : "");
            renamed = true;
        }
        if (renamed && window->ext_handle) {
            struct wlr_ext_foreign_toplevel_handle_v1_state state = {.title = title ? title : "",
                                                                      .app_id = app_id ? app_id : ""};
            wlr_ext_foreign_toplevel_handle_v1_update_state(window->ext_handle, &state);
        }
        uint32_t want = (window->maximized ? WLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED : 0) |
                        (window->minimized ? WLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED : 0) |
                        (window == focused && !window->minimized ? WLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED : 0) |
                        (window->fullscreen ? WLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN : 0);
        if (want != handle->state) {
            wlr_foreign_toplevel_handle_v1_set_maximized(handle, want & WLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED);
            wlr_foreign_toplevel_handle_v1_set_minimized(handle, want & WLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED);
            wlr_foreign_toplevel_handle_v1_set_activated(handle, want & WLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED);
            wlr_foreign_toplevel_handle_v1_set_fullscreen(handle,
                                                          want & WLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN);
        }
        struct wlr_box box = window_target(window);
        struct wlr_output *output = output_at(box.x + box.width / 2.0, box.y + box.height / 2.0);
        if (output != window->handle_output) {
            if (window->handle_output)
                wlr_foreign_toplevel_handle_v1_output_leave(handle, window->handle_output);
            if (output)
                wlr_foreign_toplevel_handle_v1_output_enter(handle, output);
            window->handle_output = output;
        }
    }
}

/* Asking for attention: marked, or cleared once it has the focus. */
void window_set_urgent(struct window *window, bool urgent)
{
    if (window->urgent == urgent || (urgent && (!window->mapped || window == window_focused())))
        return;
    window->urgent = urgent;
    mode_urgent(window);
    workspaces_changed();
}
