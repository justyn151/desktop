/* Whether a window hides an output, so a video wallpaper under it can stop.
   Plasma says where the windows are to programs it lets know
   (org_kde_plasma_window_management): those whose .desktop file asks for it,
   as callia-picker.desktop does. Without it nothing is known, and a video
   plays on.

   One counts when it's the active one, so on the desktop that's shown, and
   maximized or fullscreen: what shows beside it is the panel's. */
#define _GNU_SOURCE
#include "callia.h"

#include "plasma-window-management-client-protocol.h"

#include <stdlib.h>
#include <string.h>

struct window {
    struct wl_list link;
    struct org_kde_plasma_window *handle;
    uint32_t state;
    int x, y, w, h;
};

static struct {
    struct wl_registry *registry;
    uint32_t global, version; /* Plasma's, once it's said to be there. */
    struct org_kde_plasma_window_management *manager;
    struct wl_list windows;
    bool changed;
} p;

static void window_state(void *data, struct org_kde_plasma_window *handle, uint32_t state)
{
    (void)handle;
    struct window *window = data;
    if (window->state != state)
        p.changed = true;
    window->state = state;
}

static void window_geometry(void *data, struct org_kde_plasma_window *handle, int32_t x, int32_t y, uint32_t w,
                            uint32_t h)
{
    (void)handle;
    struct window *window = data;
    window->x = x, window->y = y, window->w = (int)w, window->h = (int)h;
    p.changed = true;
}

static void window_free(struct window *window)
{
    org_kde_plasma_window_destroy(window->handle);
    wl_list_remove(&window->link);
    free(window);
}

static void window_unmapped(void *data, struct org_kde_plasma_window *handle)
{
    (void)handle;
    window_free(data);
    p.changed = true;
}

static void no_text(void *data, struct org_kde_plasma_window *handle, const char *text)
{
    (void)data, (void)handle, (void)text;
}
static void no_texts(void *data, struct org_kde_plasma_window *handle, const char *a, const char *b)
{
    (void)data, (void)handle, (void)a, (void)b;
}
static void no_number(void *data, struct org_kde_plasma_window *handle, int32_t number)
{
    (void)data, (void)handle, (void)number;
}
static void no_count(void *data, struct org_kde_plasma_window *handle, uint32_t number)
{
    (void)data, (void)handle, (void)number;
}
static void no_event(void *data, struct org_kde_plasma_window *handle)
{
    (void)data, (void)handle;
}
static void no_parent(void *data, struct org_kde_plasma_window *handle, struct org_kde_plasma_window *parent)
{
    (void)data, (void)handle, (void)parent;
}

/* Those up to version 16, which is what's bound. */
static const struct org_kde_plasma_window_listener window_listener = {
    .title_changed = no_text,
    .app_id_changed = no_text,
    .state_changed = window_state,
    .virtual_desktop_changed = no_number,
    .themed_icon_name_changed = no_text,
    .unmapped = window_unmapped,
    .initial_state = no_event,
    .parent_window = no_parent,
    .geometry = window_geometry,
    .icon_changed = no_event,
    .pid_changed = no_count,
    .virtual_desktop_entered = no_text,
    .virtual_desktop_left = no_text,
    .application_menu = no_texts,
    .activity_entered = no_text,
    .activity_left = no_text,
    .resource_name_changed = no_text,
};

static void manager_window(void *data, struct org_kde_plasma_window_management *manager, uint32_t id, const char *uuid)
{
    (void)data, (void)id;
    struct window *window = calloc(1, sizeof *window);
    if (!window)
        return;
    window->handle = org_kde_plasma_window_management_get_window_by_uuid(manager, uuid);
    if (!window->handle) {
        free(window);
        return;
    }
    wl_list_insert(&p.windows, &window->link);
    org_kde_plasma_window_add_listener(window->handle, &window_listener, window);
}

static void no_desktop(void *data, struct org_kde_plasma_window_management *manager, uint32_t state)
{
    (void)data, (void)manager, (void)state;
}
static void no_window(void *data, struct org_kde_plasma_window_management *manager, uint32_t id)
{
    (void)data, (void)manager, (void)id;
}
static void no_order(void *data, struct org_kde_plasma_window_management *manager, struct wl_array *ids)
{
    (void)data, (void)manager, (void)ids;
}
static void no_order_text(void *data, struct org_kde_plasma_window_management *manager, const char *uuids)
{
    (void)data, (void)manager, (void)uuids;
}

static const struct org_kde_plasma_window_management_listener manager_listener = {
    .show_desktop_changed = no_desktop,
    .window = no_window,
    .stacking_order_changed = no_order,
    .stacking_order_uuid_changed = no_order_text,
    .window_with_uuid = manager_window,
};

/* A global the compositor has: kept in mind, if it's this. */
void windows_global(struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    if (version >= 13 && strcmp(interface, org_kde_plasma_window_management_interface.name) == 0)
        p.registry = registry, p.global = name, p.version = version < 16 ? version : 16;
}

/* Something wants to know: from now on they're followed. */
void windows_follow(void)
{
    if (p.manager || !p.registry)
        return;
    p.manager = wl_registry_bind(p.registry, p.global, &org_kde_plasma_window_management_interface, p.version);
    if (!p.manager)
        return;
    wl_list_init(&p.windows);
    org_kde_plasma_window_management_add_listener(p.manager, &manager_listener, NULL);
}

/* Whether any came, went, moved or changed since this was last asked. */
bool windows_changed(void)
{
    bool changed = p.changed;
    p.changed = false;
    return changed;
}

bool windows_hide(int x, int y, int w, int h)
{
    if (!p.manager || w <= 0 || h <= 0)
        return false;
    const uint32_t active = ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_ACTIVE,
                   full = ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MAXIMIZED |
                          ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_FULLSCREEN;
    struct window *window;
    wl_list_for_each(window, &p.windows, link) {
        if (!(window->state & active) || !(window->state & full) ||
            (window->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MINIMIZED))
            continue;
        int left = window->x > x ? window->x : x, top = window->y > y ? window->y : y;
        int right = window->x + window->w < x + w ? window->x + window->w : x + w;
        int bottom = window->y + window->h < y + h ? window->y + window->h : y + h;
        if (right > left && bottom > top && (double)(right - left) * (bottom - top) >= 0.8 * w * h)
            return true;
    }
    return false;
}

void windows_stop(void)
{
    if (!p.manager)
        return;
    struct window *window, *next;
    wl_list_for_each_safe(window, next, &p.windows, link) window_free(window);
    org_kde_plasma_window_management_destroy(p.manager);
    p.manager = NULL;
}
