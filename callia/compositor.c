#define _GNU_SOURCE
#include "callia.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lauxlib.h>
#include <lua.h>
#include <wayland-client.h>

#include "dwl-ipc-unstable-v2-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "livia-mode-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "wlr-output-management-unstable-v1-client-protocol.h"

/* The compositor service: workspaces, the focused window and the layout,
   per output, and every window. Components see only the `compositor`
   table.

   Under livia, the workspaces come over ext-workspace-v1 (which is shown,
   which is urgent, activating one), the window list over
   wlr-foreign-toplevel-management, and from livia-mode-v1 the mode, each
   window's urgency (version 2) and its workspace and whether it floats
   (version 6), which together give each workspace's windows. Under dwl,
   everything but the window list comes over dwl-ipc-unstable-v2. */

#define MAX_TAGS 32

struct tag {
    bool active, urgent, focused;
    uint32_t clients;
};

struct monitor {
    struct wl_list link;
    struct wl_output *wl_output;
    struct zdwl_ipc_output_v2 *ipc;
    bool active; /* Focused. */
    struct tag tags[MAX_TAGS];
    char *title, *app_id, *layout;
    bool fullscreen, floating;
    /* What arrives before frame, applied then. */
    struct monitor_state {
        bool active;
        struct tag tags[MAX_TAGS];
        char *title, *app_id, *layout;
        bool fullscreen, floating;
    } pending;
};

static struct {
    struct zdwl_ipc_manager_v2 *manager;
    uint32_t tag_count;
    struct wl_list monitors;
    bool ready;
} dwl = {.monitors = {&dwl.monitors, &dwl.monitors}};

static void replace(char **slot, const char *text)
{
    free(*slot);
    *slot = text ? strdup(text) : NULL;
}

static void ipc_toggle_visibility(void *data, struct zdwl_ipc_output_v2 *ipc)
{
    (void)data, (void)ipc;
}

static void ipc_active(void *data, struct zdwl_ipc_output_v2 *ipc, uint32_t active)
{
    (void)ipc;
    struct monitor *monitor = data;
    monitor->pending.active = active != 0;
}

static void ipc_tag(void *data, struct zdwl_ipc_output_v2 *ipc, uint32_t index, uint32_t state, uint32_t clients,
                    uint32_t focused)
{
    (void)ipc;
    struct monitor *monitor = data;
    if (index >= MAX_TAGS)
        return;
    monitor->pending.tags[index] = (struct tag){
        .active = state & ZDWL_IPC_OUTPUT_V2_TAG_STATE_ACTIVE,
        .urgent = state & ZDWL_IPC_OUTPUT_V2_TAG_STATE_URGENT,
        .focused = focused != 0,
        .clients = clients,
    };
}

static void ipc_layout(void *data, struct zdwl_ipc_output_v2 *ipc, uint32_t layout)
{
    (void)data, (void)ipc, (void)layout;
}

static void ipc_title(void *data, struct zdwl_ipc_output_v2 *ipc, const char *title)
{
    (void)ipc;
    struct monitor *monitor = data;
    replace(&monitor->pending.title, title);
}

static void ipc_appid(void *data, struct zdwl_ipc_output_v2 *ipc, const char *app_id)
{
    (void)ipc;
    struct monitor *monitor = data;
    replace(&monitor->pending.app_id, app_id);
}

static void ipc_layout_symbol(void *data, struct zdwl_ipc_output_v2 *ipc, const char *layout)
{
    (void)ipc;
    struct monitor *monitor = data;
    replace(&monitor->pending.layout, layout);
}

static void ipc_fullscreen(void *data, struct zdwl_ipc_output_v2 *ipc, uint32_t fullscreen)
{
    (void)ipc;
    struct monitor *monitor = data;
    monitor->pending.fullscreen = fullscreen != 0;
}

static void ipc_floating(void *data, struct zdwl_ipc_output_v2 *ipc, uint32_t floating)
{
    (void)ipc;
    struct monitor *monitor = data;
    monitor->pending.floating = floating != 0;
}

static void ipc_focused_geometry(void *data, struct zdwl_ipc_output_v2 *ipc, int32_t x, int32_t y, int32_t width,
                                 int32_t height)
{
    (void)data, (void)ipc, (void)x, (void)y, (void)width, (void)height;
}

static bool same_text(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

/* Everything for this output has arrived: show it, if anything changed. */
static void ipc_frame(void *data, struct zdwl_ipc_output_v2 *ipc)
{
    (void)ipc;
    struct monitor *monitor = data;
    struct monitor_state *p = &monitor->pending;
    bool changed = !dwl.ready || p->active != monitor->active || p->fullscreen != monitor->fullscreen ||
                   p->floating != monitor->floating || memcmp(p->tags, monitor->tags, sizeof p->tags) != 0 ||
                   !same_text(p->title, monitor->title) || !same_text(p->app_id, monitor->app_id) ||
                   !same_text(p->layout, monitor->layout);
    monitor->active = p->active;
    monitor->fullscreen = p->fullscreen;
    monitor->floating = p->floating;
    memcpy(monitor->tags, p->tags, sizeof p->tags);
    replace(&monitor->title, p->title);
    replace(&monitor->app_id, p->app_id);
    replace(&monitor->layout, p->layout);
    dwl.ready = true;
    if (changed)
        services_changed(WATCH_COMPOSITOR);
}

static const struct zdwl_ipc_output_v2_listener ipc_listener = {
    .toggle_visibility = ipc_toggle_visibility,
    .active = ipc_active,
    .tag = ipc_tag,
    .layout = ipc_layout,
    .title = ipc_title,
    .appid = ipc_appid,
    .layout_symbol = ipc_layout_symbol,
    .frame = ipc_frame,
    .fullscreen = ipc_fullscreen,
    .floating = ipc_floating,
    .focused_geometry = ipc_focused_geometry,
};

static void manager_tags(void *data, struct zdwl_ipc_manager_v2 *manager, uint32_t amount)
{
    (void)data, (void)manager;
    dwl.tag_count = amount < MAX_TAGS ? amount : MAX_TAGS;
}

static void manager_layout(void *data, struct zdwl_ipc_manager_v2 *manager, const char *name)
{
    (void)data, (void)manager, (void)name;
}

static const struct zdwl_ipc_manager_v2_listener manager_listener = {.tags = manager_tags, .layout = manager_layout};

static void monitor_watch(struct monitor *monitor)
{
    if (!dwl.manager || monitor->ipc)
        return;
    monitor->ipc = zdwl_ipc_manager_v2_get_output(dwl.manager, monitor->wl_output);
    zdwl_ipc_output_v2_add_listener(monitor->ipc, &ipc_listener, monitor);
}

/* ext-workspace-v1: livia's workspaces, one group over every output. */

struct workspace {
    struct wl_list link; /* ext.workspaces */
    struct ext_workspace_handle_v1 *handle;
    uint32_t index; /* Its first coordinate, from 0; UINT32_MAX until said. */
    bool active, urgent;
};

struct workspace_group {
    struct wl_list link; /* ext.groups */
    struct ext_workspace_group_handle_v1 *handle;
};

static struct {
    struct ext_workspace_manager_v1 *manager;
    struct wl_list workspaces, groups;
    bool ready; /* The first done has come. */
} ext = {.workspaces = {&ext.workspaces, &ext.workspaces}, .groups = {&ext.groups, &ext.groups}};

static void workspace_id(void *data, struct ext_workspace_handle_v1 *handle, const char *id)
{
    (void)data, (void)handle, (void)id;
}

static void workspace_name(void *data, struct ext_workspace_handle_v1 *handle, const char *name)
{
    (void)data, (void)handle, (void)name;
}

static void workspace_coordinates(void *data, struct ext_workspace_handle_v1 *handle, struct wl_array *coordinates)
{
    (void)handle;
    struct workspace *workspace = data;
    if (coordinates->size >= sizeof(uint32_t))
        workspace->index = *(uint32_t *)coordinates->data;
}

static void workspace_state(void *data, struct ext_workspace_handle_v1 *handle, uint32_t state)
{
    (void)handle;
    struct workspace *workspace = data;
    workspace->active = state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE;
    workspace->urgent = state & EXT_WORKSPACE_HANDLE_V1_STATE_URGENT;
}

static void workspace_capabilities(void *data, struct ext_workspace_handle_v1 *handle, uint32_t capabilities)
{
    (void)data, (void)handle, (void)capabilities;
}

static void workspace_free(struct workspace *workspace)
{
    ext_workspace_handle_v1_destroy(workspace->handle);
    wl_list_remove(&workspace->link);
    free(workspace);
}

static void workspace_removed(void *data, struct ext_workspace_handle_v1 *handle)
{
    (void)handle;
    workspace_free(data);
    services_changed(WATCH_COMPOSITOR);
}

static const struct ext_workspace_handle_v1_listener workspace_listener = {
    .id = workspace_id, .name = workspace_name, .coordinates = workspace_coordinates,
    .state = workspace_state, .capabilities = workspace_capabilities, .removed = workspace_removed,
};

static void group_capabilities(void *data, struct ext_workspace_group_handle_v1 *handle, uint32_t capabilities)
{
    (void)data, (void)handle, (void)capabilities;
}

static void group_output(void *data, struct ext_workspace_group_handle_v1 *handle, struct wl_output *output)
{
    (void)data, (void)handle, (void)output;
}

static void group_workspace(void *data, struct ext_workspace_group_handle_v1 *handle,
                            struct ext_workspace_handle_v1 *workspace)
{
    (void)data, (void)handle, (void)workspace;
}

static void group_free(struct workspace_group *group)
{
    ext_workspace_group_handle_v1_destroy(group->handle);
    wl_list_remove(&group->link);
    free(group);
}

static void group_removed(void *data, struct ext_workspace_group_handle_v1 *handle)
{
    (void)handle;
    group_free(data);
}

static const struct ext_workspace_group_handle_v1_listener group_listener = {
    .capabilities = group_capabilities, .output_enter = group_output, .output_leave = group_output,
    .workspace_enter = group_workspace, .workspace_leave = group_workspace, .removed = group_removed,
};

static void ext_group(void *data, struct ext_workspace_manager_v1 *manager, struct ext_workspace_group_handle_v1 *handle)
{
    (void)data, (void)manager;
    struct workspace_group *group = calloc(1, sizeof *group);
    if (!group) {
        ext_workspace_group_handle_v1_destroy(handle);
        return;
    }
    group->handle = handle;
    wl_list_insert(&ext.groups, &group->link);
    ext_workspace_group_handle_v1_add_listener(handle, &group_listener, group);
}

static void ext_workspace(void *data, struct ext_workspace_manager_v1 *manager, struct ext_workspace_handle_v1 *handle)
{
    (void)data, (void)manager;
    struct workspace *workspace = calloc(1, sizeof *workspace);
    if (!workspace) {
        ext_workspace_handle_v1_destroy(handle);
        return;
    }
    workspace->handle = handle;
    workspace->index = UINT32_MAX;
    wl_list_insert(ext.workspaces.prev, &workspace->link);
    ext_workspace_handle_v1_add_listener(handle, &workspace_listener, workspace);
}

static void ext_done(void *data, struct ext_workspace_manager_v1 *manager)
{
    (void)data, (void)manager;
    ext.ready = true;
    services_changed(WATCH_COMPOSITOR);
}

static void ext_finished(void *data, struct ext_workspace_manager_v1 *manager)
{
    (void)data;
    ext_workspace_manager_v1_destroy(manager);
    ext.manager = NULL;
    ext.ready = false;
    services_changed(WATCH_COMPOSITOR);
}

static const struct ext_workspace_manager_v1_listener ext_listener = {
    .workspace_group = ext_group, .workspace = ext_workspace, .done = ext_done, .finished = ext_finished,
};

/* The window list: a toplevel handle per window, in the order they
   opened. */

struct window {
    struct wl_list link; /* windows */
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    lua_Integer id; /* Components name it by this, never reused. */
    char *title, *app_id;
    bool focused, minimized, maximized, fullscreen, urgent;
    bool pending_focused, pending_minimized, pending_maximized, pending_fullscreen;
    bool done; /* Its first done has come: it's shown. */
    char *identifier; /* Its ext-foreign-toplevel-list identifier (livia-mode-v1 3), for capturing it. */
    lua_Integer recent; /* Higher for the more recently focused; 0 never seen focused. */
    char *thumbnail; /* Its image's name among render's, once captured. */
    int thumbnail_width, thumbnail_height;
    unsigned thumbnail_count;
    struct wl_output *output; /* The output it was last said to enter; NULL for none. */
    int workspace; /* From 0 (livia-mode-v1 6's place); -1 until said. */
    bool floating;
};

/* Focus order: each window focused gets the next. livia names the windows
   most recently focused first on binding, below every focus seen since. */
static lua_Integer recent_clock = 0, recent_seed = 0;

static struct zwlr_foreign_toplevel_manager_v1 *toplevel_manager;
static struct wl_list windows = {&windows, &windows};
static lua_Integer next_window_id = 1;

static void window_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, const char *title)
{
    (void)handle;
    replace(&((struct window *)data)->title, title);
}

static void window_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, const char *app_id)
{
    (void)handle;
    replace(&((struct window *)data)->app_id, app_id);
}

static void window_output_enter(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output)
{
    (void)handle;
    ((struct window *)data)->output = output;
}

static void window_output_leave(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output)
{
    (void)handle;
    struct window *window = data;
    if (window->output == output)
        window->output = NULL;
}

static void window_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_array *states)
{
    (void)handle;
    struct window *window = data;
    window->pending_focused = window->pending_minimized = false;
    window->pending_maximized = window->pending_fullscreen = false;
    uint32_t *state;
    wl_array_for_each(state, states) {
        if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED)
            window->pending_focused = true;
        else if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED)
            window->pending_minimized = true;
        else if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED)
            window->pending_maximized = true;
        else if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN)
            window->pending_fullscreen = true;
    }
}

static void window_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)handle;
    struct window *window = data;
    bool was_focused = window->focused && window->done;
    window->focused = window->pending_focused;
    window->minimized = window->pending_minimized;
    window->maximized = window->pending_maximized;
    window->fullscreen = window->pending_fullscreen;
    if (window->focused && !was_focused)
        window->recent = ++recent_clock;
    window->done = true;
    services_changed(WATCH_COMPOSITOR);
}

static void window_free(struct window *window)
{
    zwlr_foreign_toplevel_handle_v1_destroy(window->handle);
    wl_list_remove(&window->link);
    if (window->thumbnail)
        render_image_drop(window->thumbnail);
    free(window->thumbnail);
    free(window->identifier);
    free(window->title);
    free(window->app_id);
    free(window);
}

static void window_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)handle;
    window_free(data);
    services_changed(WATCH_COMPOSITOR);
}

static void window_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
                          struct zwlr_foreign_toplevel_handle_v1 *parent)
{
    (void)data, (void)handle, (void)parent;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener window_listener = {
    .title = window_title,
    .app_id = window_app_id,
    .output_enter = window_output_enter,
    .output_leave = window_output_leave,
    .state = window_state,
    .done = window_done,
    .closed = window_closed,
    .parent = window_parent,
};

static void manager_toplevel(void *data, struct zwlr_foreign_toplevel_manager_v1 *manager,
                             struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)data, (void)manager;
    struct window *window = calloc(1, sizeof *window);
    if (!window) {
        zwlr_foreign_toplevel_handle_v1_destroy(handle);
        return;
    }
    window->handle = handle;
    window->id = next_window_id++;
    window->workspace = -1;
    wl_list_insert(windows.prev, &window->link);
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &window_listener, window);
}

static void manager_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *manager)
{
    (void)data;
    zwlr_foreign_toplevel_manager_v1_destroy(manager);
    toplevel_manager = NULL;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener toplevel_manager_listener = {
    .toplevel = manager_toplevel, .finished = manager_finished};

static struct window *window_of(struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    struct window *window;
    wl_list_for_each(window, &windows, link) {
        if (window->handle == handle)
            return window;
    }
    return NULL;
}

/* livia's mode, floating or tiling (livia-mode-v1); -1 under another
   compositor. */
static struct livia_mode_manager_v1 *mode_manager;
static int mode = -1;

static void mode_event(void *data, struct livia_mode_manager_v1 *manager, uint32_t value)
{
    (void)data, (void)manager;
    mode = (int)value;
    services_changed(WATCH_COMPOSITOR);
}

/* Since version 2: a window asking for attention, or no longer. */
static void mode_urgent(void *data, struct livia_mode_manager_v1 *manager,
                        struct zwlr_foreign_toplevel_handle_v1 *handle, uint32_t urgent)
{
    (void)data, (void)manager;
    struct window *window = handle ? window_of(handle) : NULL;
    if (window && window->urgent != (urgent != 0)) {
        window->urgent = urgent != 0;
        services_changed(WATCH_COMPOSITOR);
    }
}

/* Since version 3: a window's identifier in ext-foreign-toplevel-list, on
   binding (the most recently focused first) and as each window comes. */
static void mode_identifier(void *data, struct livia_mode_manager_v1 *manager,
                            struct zwlr_foreign_toplevel_handle_v1 *handle, const char *identifier)
{
    (void)data, (void)manager;
    struct window *window = handle ? window_of(handle) : NULL;
    if (!window)
        return;
    replace(&window->identifier, identifier);
    if (!window->recent)
        window->recent = --recent_seed; /* Below any focus seen, in livia's order. */
}

/* Since version 6: the workspace a window is on, and whether it floats. */
static void mode_place(void *data, struct livia_mode_manager_v1 *manager,
                       struct zwlr_foreign_toplevel_handle_v1 *handle, uint32_t workspace, uint32_t floating)
{
    (void)data, (void)manager;
    struct window *window = handle ? window_of(handle) : NULL;
    if (!window)
        return;
    window->workspace = workspace < MAX_TAGS ? (int)workspace : -1;
    window->floating = floating != 0;
    services_changed(WATCH_COMPOSITOR);
}

static const struct livia_mode_manager_v1_listener mode_listener = {
    .mode = mode_event, .urgent = mode_urgent, .identifier = mode_identifier, .place = mode_place};

/* livia's workspaces: ext-workspace's, with each window's from
   livia-mode-v1 6. Otherwise dwl's IPC. */
static bool livia_workspaces(void)
{
    return ext.manager && ext.ready && toplevel_manager && mode_manager &&
           livia_mode_manager_v1_get_version(mode_manager) >= LIVIA_MODE_MANAGER_V1_PLACE_SINCE_VERSION;
}

/* The focused window, under livia; NULL for none. */
static struct window *focused_window(void)
{
    struct window *window;
    wl_list_for_each(window, &windows, link) {
        if (window->done && window->focused && !window->minimized)
            return window;
    }
    return NULL;
}

/* livia's workspace I (from 1), or NULL. */
static struct workspace *workspace_at(lua_Integer i)
{
    struct workspace *workspace;
    wl_list_for_each(workspace, &ext.workspaces, link) {
        if ((lua_Integer)workspace->index + 1 == i)
            return workspace;
    }
    return NULL;
}

/* Since version 5: whether windows cover a layer surface. */
struct cover_watch {
    void (*changed)(void *data, bool covered);
    void *data;
};

static void cover_covered(void *data, struct livia_cover_v1 *cover, uint32_t covered)
{
    (void)cover;
    struct cover_watch *watch = data;
    watch->changed(watch->data, covered != 0);
}

static const struct livia_cover_v1_listener cover_listener = {.covered = cover_covered};

struct livia_cover_v1 *compositor_cover(struct wl_surface *surface, void (*changed)(void *data, bool covered),
                                        void *data)
{
    if (!mode_manager || livia_mode_manager_v1_get_version(mode_manager) < LIVIA_MODE_MANAGER_V1_GET_COVER_SINCE_VERSION)
        return NULL;
    struct cover_watch *watch = malloc(sizeof *watch);
    if (!watch)
        return NULL;
    watch->changed = changed, watch->data = data;
    struct livia_cover_v1 *cover = livia_mode_manager_v1_get_cover(mode_manager, surface);
    if (!cover) {
        free(watch);
        return NULL;
    }
    livia_cover_v1_add_listener(cover, &cover_listener, watch);
    return cover;
}

void compositor_cover_free(struct livia_cover_v1 *cover)
{
    if (!cover)
        return;
    free(livia_cover_v1_get_user_data(cover));
    livia_cover_v1_destroy(cover);
}

/* Displays: every output the compositor has, on or off, with its modes,
   over wlr-output-management (read only: Settings changes them through
   livia.conf's [monitor], which livia applies on save). */

struct display_mode {
    struct wl_list link;
    struct zwlr_output_mode_v1 *handle;
    int32_t width, height, refresh; /* refresh in mHz, 0 when unknown. */
    bool preferred;
};

struct display {
    struct wl_list link;
    struct zwlr_output_head_v1 *handle;
    char *name, *description, *make, *model;
    int32_t physical_width, physical_height; /* mm */
    bool enabled;
    struct display_mode *current;
    int32_t x, y, transform;
    double scale;
    struct wl_list modes;
};

static struct {
    struct zwlr_output_manager_v1 *manager;
    struct wl_list heads;
    bool ready;
} displays = {.heads = {&displays.heads, &displays.heads}};

static void mode_size(void *data, struct zwlr_output_mode_v1 *handle, int32_t width, int32_t height)
{
    (void)handle;
    struct display_mode *mode = data;
    mode->width = width, mode->height = height;
}

static void mode_refresh(void *data, struct zwlr_output_mode_v1 *handle, int32_t refresh)
{
    (void)handle;
    ((struct display_mode *)data)->refresh = refresh;
}

static void mode_preferred(void *data, struct zwlr_output_mode_v1 *handle)
{
    (void)handle;
    ((struct display_mode *)data)->preferred = true;
}

static void display_mode_free(struct display_mode *mode)
{
    wl_list_remove(&mode->link);
    if (mode->handle)
        zwlr_output_mode_v1_destroy(mode->handle);
    free(mode);
}

static void mode_finished(void *data, struct zwlr_output_mode_v1 *handle);

static const struct zwlr_output_mode_v1_listener display_mode_listener = {
    .size = mode_size, .refresh = mode_refresh, .preferred = mode_preferred, .finished = mode_finished,
};

static void head_name(void *data, struct zwlr_output_head_v1 *handle, const char *name)
{
    (void)handle;
    replace(&((struct display *)data)->name, name);
}

static void head_description(void *data, struct zwlr_output_head_v1 *handle, const char *description)
{
    (void)handle;
    replace(&((struct display *)data)->description, description);
}

static void head_physical_size(void *data, struct zwlr_output_head_v1 *handle, int32_t width, int32_t height)
{
    (void)handle;
    struct display *display = data;
    display->physical_width = width, display->physical_height = height;
}

static void head_mode(void *data, struct zwlr_output_head_v1 *handle, struct zwlr_output_mode_v1 *mode_handle)
{
    (void)handle;
    struct display *display = data;
    struct display_mode *mode = calloc(1, sizeof *mode);
    if (!mode) {
        zwlr_output_mode_v1_destroy(mode_handle);
        return;
    }
    mode->handle = mode_handle;
    wl_list_insert(display->modes.prev, &mode->link);
    zwlr_output_mode_v1_add_listener(mode_handle, &display_mode_listener, mode);
}

static void head_enabled(void *data, struct zwlr_output_head_v1 *handle, int32_t enabled)
{
    (void)handle;
    struct display *display = data;
    display->enabled = enabled != 0;
    if (!display->enabled)
        display->current = NULL;
}

static void head_current_mode(void *data, struct zwlr_output_head_v1 *handle, struct zwlr_output_mode_v1 *mode_handle)
{
    (void)handle;
    struct display *display = data;
    struct display_mode *mode;
    wl_list_for_each(mode, &display->modes, link) if (mode->handle == mode_handle) display->current = mode;
}

static void head_position(void *data, struct zwlr_output_head_v1 *handle, int32_t x, int32_t y)
{
    (void)handle;
    struct display *display = data;
    display->x = x, display->y = y;
}

static void head_transform(void *data, struct zwlr_output_head_v1 *handle, int32_t transform)
{
    (void)handle;
    ((struct display *)data)->transform = transform;
}

static void head_scale(void *data, struct zwlr_output_head_v1 *handle, wl_fixed_t scale)
{
    (void)handle;
    ((struct display *)data)->scale = wl_fixed_to_double(scale);
}

static void display_free(struct display *display)
{
    struct display_mode *mode, *next;
    wl_list_for_each_safe(mode, next, &display->modes, link) display_mode_free(mode);
    wl_list_remove(&display->link);
    if (display->handle)
        zwlr_output_head_v1_destroy(display->handle);
    free(display->name);
    free(display->description);
    free(display->make);
    free(display->model);
    free(display);
}

static void head_finished(void *data, struct zwlr_output_head_v1 *handle)
{
    (void)handle;
    display_free(data);
    services_changed(WATCH_COMPOSITOR);
}

static void head_make(void *data, struct zwlr_output_head_v1 *handle, const char *make)
{
    (void)handle;
    replace(&((struct display *)data)->make, make);
}

static void head_model(void *data, struct zwlr_output_head_v1 *handle, const char *model)
{
    (void)handle;
    replace(&((struct display *)data)->model, model);
}

static void head_serial(void *data, struct zwlr_output_head_v1 *handle, const char *serial)
{
    (void)data, (void)handle, (void)serial;
}

static void head_adaptive_sync(void *data, struct zwlr_output_head_v1 *handle, uint32_t state)
{
    (void)data, (void)handle, (void)state;
}

static const struct zwlr_output_head_v1_listener display_head_listener = {
    .name = head_name, .description = head_description, .physical_size = head_physical_size,
    .mode = head_mode, .enabled = head_enabled, .current_mode = head_current_mode,
    .position = head_position, .transform = head_transform, .scale = head_scale,
    .finished = head_finished, .make = head_make, .model = head_model,
    .serial_number = head_serial, .adaptive_sync = head_adaptive_sync,
};

/* A mode the compositor took away: the head forgets it. */
static void mode_finished(void *data, struct zwlr_output_mode_v1 *handle)
{
    (void)handle;
    struct display_mode *mode = data;
    struct display *display;
    wl_list_for_each(display, &displays.heads, link) if (display->current == mode) display->current = NULL;
    display_mode_free(mode);
}

static void outputs_head(void *data, struct zwlr_output_manager_v1 *manager, struct zwlr_output_head_v1 *handle)
{
    (void)data, (void)manager;
    struct display *display = calloc(1, sizeof *display);
    if (!display) {
        zwlr_output_head_v1_destroy(handle);
        return;
    }
    display->handle = handle;
    display->scale = 1;
    wl_list_init(&display->modes);
    wl_list_insert(displays.heads.prev, &display->link);
    zwlr_output_head_v1_add_listener(handle, &display_head_listener, display);
}

static void outputs_done(void *data, struct zwlr_output_manager_v1 *manager, uint32_t serial)
{
    (void)data, (void)manager, (void)serial;
    displays.ready = true;
    services_changed(WATCH_COMPOSITOR);
}

static void outputs_finished(void *data, struct zwlr_output_manager_v1 *manager)
{
    (void)data, (void)manager;
}

static const struct zwlr_output_manager_v1_listener outputs_listener = {
    .head = outputs_head, .done = outputs_done, .finished = outputs_finished,
};

bool compositor_bind(struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    if (strcmp(interface, ext_workspace_manager_v1_interface.name) == 0 && !ext.manager) {
        ext.manager = wl_registry_bind(registry, name, &ext_workspace_manager_v1_interface, 1);
        ext_workspace_manager_v1_add_listener(ext.manager, &ext_listener, NULL);
        return true;
    }
    /* livia advertises the window list before the mode, so its handles are
       here before the urgent events that name them. */
    if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0 && !toplevel_manager) {
        toplevel_manager =
            wl_registry_bind(registry, name, &zwlr_foreign_toplevel_manager_v1_interface, version < 3 ? version : 3);
        zwlr_foreign_toplevel_manager_v1_add_listener(toplevel_manager, &toplevel_manager_listener, NULL);
        return true;
    }
    if (strcmp(interface, zwlr_output_manager_v1_interface.name) == 0 && !displays.manager) {
        displays.manager =
            wl_registry_bind(registry, name, &zwlr_output_manager_v1_interface, version < 4 ? version : 4);
        zwlr_output_manager_v1_add_listener(displays.manager, &outputs_listener, NULL);
        return true;
    }
    if (strcmp(interface, livia_mode_manager_v1_interface.name) == 0 && !mode_manager) {
        mode_manager = wl_registry_bind(registry, name, &livia_mode_manager_v1_interface, version < 6 ? version : 6);
        livia_mode_manager_v1_add_listener(mode_manager, &mode_listener, NULL);
        return true;
    }
    if (strcmp(interface, zdwl_ipc_manager_v2_interface.name) != 0 || dwl.manager)
        return false;
    dwl.manager = wl_registry_bind(registry, name, &zdwl_ipc_manager_v2_interface, version < 2 ? version : 2);
    zdwl_ipc_manager_v2_add_listener(dwl.manager, &manager_listener, NULL);
    struct monitor *monitor;
    wl_list_for_each(monitor, &dwl.monitors, link) monitor_watch(monitor);
    return true;
}

void compositor_output_add(struct wl_output *wl_output)
{
    struct monitor *monitor = calloc(1, sizeof *monitor);
    if (!monitor)
        return;
    monitor->wl_output = wl_output;
    wl_list_insert(dwl.monitors.prev, &monitor->link);
    monitor_watch(monitor);
}

static void monitor_free(struct monitor *monitor)
{
    if (monitor->ipc)
        zdwl_ipc_output_v2_release(monitor->ipc);
    free(monitor->title);
    free(monitor->app_id);
    free(monitor->layout);
    free(monitor->pending.title);
    free(monitor->pending.app_id);
    free(monitor->pending.layout);
    wl_list_remove(&monitor->link);
    free(monitor);
}

void compositor_output_remove(struct wl_output *wl_output)
{
    struct monitor *monitor;
    wl_list_for_each(monitor, &dwl.monitors, link) {
        if (monitor->wl_output == wl_output) {
            monitor_free(monitor);
            services_changed(WATCH_COMPOSITOR);
            return;
        }
    }
}

void compositor_finish(void)
{
    struct monitor *monitor, *next;
    wl_list_for_each_safe(monitor, next, &dwl.monitors, link) monitor_free(monitor);
    if (dwl.manager)
        zdwl_ipc_manager_v2_release(dwl.manager);
    dwl.manager = NULL;
    if (mode_manager)
        livia_mode_manager_v1_destroy(mode_manager);
    mode_manager = NULL;
    mode = -1;
    struct window *window, *next_window;
    wl_list_for_each_safe(window, next_window, &windows, link) window_free(window);
    if (toplevel_manager)
        zwlr_foreign_toplevel_manager_v1_stop(toplevel_manager);
    toplevel_manager = NULL;
    struct workspace *workspace, *next_workspace;
    wl_list_for_each_safe(workspace, next_workspace, &ext.workspaces, link) workspace_free(workspace);
    struct workspace_group *group, *next_group;
    wl_list_for_each_safe(group, next_group, &ext.groups, link) group_free(group);
    if (ext.manager)
        ext_workspace_manager_v1_destroy(ext.manager);
    ext.manager = NULL;
    ext.ready = false;
    struct display *display, *next_display;
    wl_list_for_each_safe(display, next_display, &displays.heads, link) display_free(display);
    if (displays.manager)
        zwlr_output_manager_v1_destroy(displays.manager);
    displays.manager = NULL;
    displays.ready = false;
}

/* Lua */

/* The monitor a call means: the build's screen, else the focused one. */
static struct monitor *monitor_for(lua_State *L)
{
    const char *screen = script_screen(L);
    struct monitor *monitor, *focused = NULL;
    wl_list_for_each(monitor, &dwl.monitors, link) {
        const char *name = output_name(monitor->wl_output);
        if (screen && name && strcmp(screen, name) == 0)
            return monitor;
        if (monitor->active && !focused)
            focused = monitor;
    }
    if (!focused && !wl_list_empty(&dwl.monitors))
        focused = wl_container_of(dwl.monitors.next, focused, link);
    return focused;
}

static void set_bool(lua_State *L, const char *key, bool value)
{
    lua_pushboolean(L, value);
    lua_setfield(L, -2, key);
}

/* compositor.workspaces(): { index, active, occupied, urgent, focused,
   windows } for each, in order. */
static int compositor_workspaces(lua_State *L)
{
    script_reads(L, WATCH_COMPOSITOR);
    if (livia_workspaces()) {
        /* Every output shows the same: livia's workspaces are the desktop's. */
        lua_newtable(L);
        lua_Integer n = 0;
        struct workspace *workspace;
        for (lua_Integer i = 1; i <= MAX_TAGS && (workspace = workspace_at(i)); ++i) {
            uint32_t count = 0;
            bool focused = false;
            struct window *window;
            wl_list_for_each(window, &windows, link) {
                if (window->done && window->workspace == i - 1) {
                    ++count;
                    focused = focused || (window->focused && !window->minimized);
                }
            }
            lua_createtable(L, 0, 6);
            lua_pushinteger(L, i);
            lua_setfield(L, -2, "index");
            set_bool(L, "active", workspace->active);
            set_bool(L, "occupied", count > 0);
            set_bool(L, "urgent", workspace->urgent);
            set_bool(L, "focused", focused);
            lua_pushinteger(L, count);
            lua_setfield(L, -2, "windows");
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }
    struct monitor *monitor = monitor_for(L);
    lua_createtable(L, (int)dwl.tag_count, 0);
    for (uint32_t i = 0; monitor && dwl.ready && i < dwl.tag_count; ++i) {
        const struct tag *tag = &monitor->tags[i];
        lua_createtable(L, 0, 6);
        lua_pushinteger(L, i + 1);
        lua_setfield(L, -2, "index");
        set_bool(L, "active", tag->active);
        set_bool(L, "occupied", tag->clients > 0);
        set_bool(L, "urgent", tag->urgent);
        set_bool(L, "focused", tag->focused);
        lua_pushinteger(L, tag->clients);
        lua_setfield(L, -2, "windows");
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

/* compositor.window(): the focused window on the screen, { title, app_id,
   fullscreen, floating }, or nil. */
static int compositor_window(lua_State *L)
{
    script_reads(L, WATCH_COMPOSITOR);
    if (livia_workspaces()) {
        struct window *window = focused_window();
        if (!window) {
            lua_pushnil(L);
            return 1;
        }
        lua_createtable(L, 0, 4);
        lua_pushstring(L, window->title ? window->title : "");
        lua_setfield(L, -2, "title");
        lua_pushstring(L, window->app_id ? window->app_id : "");
        lua_setfield(L, -2, "app_id");
        set_bool(L, "fullscreen", window->fullscreen);
        set_bool(L, "floating", window->floating);
        return 1;
    }
    struct monitor *monitor = monitor_for(L);
    if (!monitor || ((!monitor->title || !*monitor->title) && (!monitor->app_id || !*monitor->app_id))) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 4);
    lua_pushstring(L, monitor->title ? monitor->title : "");
    lua_setfield(L, -2, "title");
    lua_pushstring(L, monitor->app_id ? monitor->app_id : "");
    lua_setfield(L, -2, "app_id");
    set_bool(L, "fullscreen", monitor->fullscreen);
    set_bool(L, "floating", monitor->floating);
    return 1;
}

static int compositor_layout(lua_State *L)
{
    script_reads(L, WATCH_COMPOSITOR);
    if (livia_workspaces()) {
        lua_pushstring(L, mode == LIVIA_MODE_MANAGER_V1_MODE_TILING ? "[]=" : "><>");
        return 1;
    }
    struct monitor *monitor = monitor_for(L);
    lua_pushstring(L, monitor && monitor->layout ? monitor->layout : "");
    return 1;
}

/* compositor.focused(): whether the screen is the focused output. */
static int compositor_focused(lua_State *L)
{
    script_reads(L, WATCH_COMPOSITOR);
    struct monitor *monitor = monitor_for(L);
    if (livia_workspaces()) {
        /* The focused window's output; with none focused, the first. */
        struct window *window = focused_window();
        struct wl_output *output = window ? window->output : NULL;
        if (!output && !wl_list_empty(&dwl.monitors)) {
            struct monitor *first = wl_container_of(dwl.monitors.next, first, link);
            output = first->wl_output;
        }
        lua_pushboolean(L, monitor && monitor->wl_output == output);
        return 1;
    }
    lua_pushboolean(L, monitor && monitor->active);
    return 1;
}

static int compositor_available(lua_State *L)
{
    script_reads(L, WATCH_COMPOSITOR);
    lua_pushboolean(L, livia_workspaces() || (dwl.manager != NULL && dwl.ready));
    return 1;
}

static uint32_t workspace_bit(lua_State *L, int index)
{
    lua_Integer i = luaL_checkinteger(L, index);
    if (livia_workspaces() ? !workspace_at(i) : i < 1 || (dwl.tag_count && i > (lua_Integer)dwl.tag_count) || i > MAX_TAGS)
        luaL_argerror(L, index, "no such workspace");
    return 1u << (i - 1);
}

/* Under livia: show workspace I. */
static void livia_view(lua_Integer i)
{
    struct workspace *workspace = workspace_at(i);
    if (!workspace)
        return;
    ext_workspace_handle_v1_activate(workspace->handle);
    ext_workspace_manager_v1_commit(ext.manager);
}

static struct monitor *acting_monitor(lua_State *L, const char *what)
{
    script_no_binding(L, what);
    struct monitor *monitor = monitor_for(L);
    return monitor && monitor->ipc ? monitor : NULL;
}

/* compositor.view(i): show workspace i alone. */
static int compositor_view(lua_State *L)
{
    struct monitor *monitor = acting_monitor(L, "compositor.view()");
    uint32_t bit = workspace_bit(L, 1);
    if (livia_workspaces())
        livia_view(luaL_checkinteger(L, 1));
    else if (monitor)
        zdwl_ipc_output_v2_set_tags(monitor->ipc, bit, 0);
    return 0;
}

/* compositor.toggle_view(i): add workspace i to the view, or take it away,
   leaving at least one. */
static int compositor_toggle_view(lua_State *L)
{
    struct monitor *monitor = acting_monitor(L, "compositor.toggle_view()");
    uint32_t bit = workspace_bit(L, 1);
    if (livia_workspaces()) { /* One shown at a time: the same as view. */
        livia_view(luaL_checkinteger(L, 1));
        return 0;
    }
    if (!monitor)
        return 0;
    uint32_t mask = 0;
    for (uint32_t i = 0; i < dwl.tag_count; ++i)
        mask |= monitor->tags[i].active ? 1u << i : 0;
    if (mask ^ bit)
        zdwl_ipc_output_v2_set_tags(monitor->ipc, mask ^ bit, 0);
    return 0;
}

/* compositor.move_window(i): the focused window to workspace i. */
static int compositor_move_window(lua_State *L)
{
    struct monitor *monitor = acting_monitor(L, "compositor.move_window()");
    uint32_t bit = workspace_bit(L, 1);
    struct window *window = livia_workspaces() ? focused_window() : NULL;
    if (window)
        livia_mode_manager_v1_set_workspace(mode_manager, window->handle, (uint32_t)(luaL_checkinteger(L, 1) - 1));
    else if (monitor && !livia_workspaces())
        zdwl_ipc_output_v2_set_client_tags(monitor->ipc, 0, bit);
    return 0;
}

/* compositor.set_layout(i): dwl's layout by its index from 1. */
static int compositor_set_layout(lua_State *L)
{
    struct monitor *monitor = acting_monitor(L, "compositor.set_layout()");
    lua_Integer i = luaL_checkinteger(L, 1);
    if (i < 1 || i > 64)
        return luaL_argerror(L, 1, "no such layout");
    if (livia_workspaces()) { /* Floating, then tiling. */
        if (i <= 2)
            livia_mode_manager_v1_set_mode(mode_manager, i == 2 ? LIVIA_MODE_MANAGER_V1_MODE_TILING
                                                                : LIVIA_MODE_MANAGER_V1_MODE_FLOATING);
    } else if (monitor)
        zdwl_ipc_output_v2_set_layout(monitor->ipc, (uint32_t)(i - 1));
    return 0;
}

/* compositor.mode(): livia's mode, "floating" or "tiling"; nil under
   another compositor. */
static int compositor_mode(lua_State *L)
{
    script_reads(L, WATCH_COMPOSITOR);
    if (mode < 0)
        lua_pushnil(L);
    else
        lua_pushstring(L, mode == LIVIA_MODE_MANAGER_V1_MODE_TILING ? "tiling" : "floating");
    return 1;
}

/* compositor.set_mode(name): "floating" or "tiling", under livia. */
static int compositor_set_mode(lua_State *L)
{
    script_no_binding(L, "compositor.set_mode()");
    static const char *const names[] = {"floating", "tiling", NULL};
    int choice = luaL_checkoption(L, 1, NULL, names);
    if (mode_manager)
        livia_mode_manager_v1_set_mode(mode_manager, choice == 1 ? LIVIA_MODE_MANAGER_V1_MODE_TILING
                                                                 : LIVIA_MODE_MANAGER_V1_MODE_FLOATING);
    return 0;
}

/* compositor.windows(): every window, in the order they opened: { id,
   title, app_id, focused, minimized, maximized, fullscreen, urgent,
   recent (higher for the more recently focused), and once captured
   thumbnail (an image name for Image), thumbnail_width, thumbnail_height }.
   Empty where the compositor has no window list (dwl). */
static int compositor_windows(lua_State *L)
{
    script_reads(L, WATCH_COMPOSITOR);
    lua_newtable(L);
    lua_Integer i = 0;
    struct window *window;
    wl_list_for_each(window, &windows, link) {
        if (!window->done)
            continue;
        lua_createtable(L, 0, 8);
        lua_pushinteger(L, window->id);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, window->title ? window->title : "");
        lua_setfield(L, -2, "title");
        lua_pushstring(L, window->app_id ? window->app_id : "");
        lua_setfield(L, -2, "app_id");
        set_bool(L, "focused", window->focused);
        set_bool(L, "minimized", window->minimized);
        set_bool(L, "maximized", window->maximized);
        set_bool(L, "fullscreen", window->fullscreen);
        set_bool(L, "urgent", window->urgent);
        lua_pushinteger(L, window->recent);
        lua_setfield(L, -2, "recent");
        if (window->thumbnail) {
            lua_pushstring(L, window->thumbnail);
            lua_setfield(L, -2, "thumbnail");
            lua_pushinteger(L, window->thumbnail_width);
            lua_setfield(L, -2, "thumbnail_width");
            lua_pushinteger(L, window->thumbnail_height);
            lua_setfield(L, -2, "thumbnail_height");
        }
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

static struct window *window_arg(lua_State *L, const char *what)
{
    script_no_binding(L, what);
    lua_Integer id = luaL_checkinteger(L, 1);
    struct window *window;
    wl_list_for_each(window, &windows, link) {
        if (window->id == id)
            return window;
    }
    return NULL; /* Closed since: nothing to do. */
}

/* compositor.focus(id): bring it forward, restored and its workspace shown. */
static int compositor_focus(lua_State *L)
{
    struct window *window = window_arg(L, "compositor.focus()");
    struct wl_seat *seat = callia_seat();
    if (window && seat)
        zwlr_foreign_toplevel_handle_v1_activate(window->handle, seat);
    return 0;
}

static int compositor_minimize(lua_State *L)
{
    struct window *window = window_arg(L, "compositor.minimize()");
    if (window)
        zwlr_foreign_toplevel_handle_v1_set_minimized(window->handle);
    return 0;
}

static int compositor_restore(lua_State *L)
{
    struct window *window = window_arg(L, "compositor.restore()");
    if (window)
        zwlr_foreign_toplevel_handle_v1_unset_minimized(window->handle);
    return 0;
}

static int compositor_close(lua_State *L)
{
    struct window *window = window_arg(L, "compositor.close()");
    if (window)
        zwlr_foreign_toplevel_handle_v1_close(window->handle);
    return 0;
}

/* compositor.capture(id): a new thumbnail of the window, which comes in
   windows()'s thumbnail when it's ready. Nothing where the compositor
   can't capture windows. */
static int compositor_capture(lua_State *L)
{
    struct window *window = window_arg(L, "compositor.capture()");
    if (window && window->identifier)
        capture_window((long long)window->id, window->identifier);
    return 0;
}

/* compositor.release_captures(): every capture stopped and every thumbnail
   dropped, when the switcher closes. */
static int compositor_release_captures(lua_State *L)
{
    script_no_binding(L, "compositor.release_captures()");
    capture_stop_all();
    struct window *window;
    wl_list_for_each(window, &windows, link) {
        if (window->thumbnail)
            render_image_drop(window->thumbnail);
        free(window->thumbnail);
        window->thumbnail = NULL;
    }
    services_changed(WATCH_COMPOSITOR);
    return 0;
}

/* compositor.can_capture(): whether thumbnails can come. */
static int compositor_can_capture(lua_State *L)
{
    lua_pushboolean(L, capture_available() && mode_manager &&
                           livia_mode_manager_v1_get_version(mode_manager) >= LIVIA_MODE_MANAGER_V1_IDENTIFIER_SINCE_VERSION);
    return 1;
}

void compositor_thumbnail(long long id, const unsigned char *pixels, int width, int height)
{
    struct window *window;
    wl_list_for_each(window, &windows, link) {
        if (window->id != id)
            continue;
        char name[64];
        snprintf(name, sizeof name, "memory:window/%lld/%u", id, ++window->thumbnail_count);
        if (!render_image_put(name, pixels, width, height))
            return;
        if (window->thumbnail)
            render_image_drop(window->thumbnail);
        replace(&window->thumbnail, name);
        window->thumbnail_width = width, window->thumbnail_height = height;
        services_changed(WATCH_COMPOSITOR);
        return;
    }
}

/* The greeter's keyboard, through livia-mode-v1 version 4: false when
   the compositor has none of it. */
static bool keyboard_requests(void)
{
    return mode_manager &&
           livia_mode_manager_v1_get_version(mode_manager) >= LIVIA_MODE_MANAGER_V1_SET_KEYBOARD_SINCE_VERSION;
}

bool compositor_keyboard_keymap(const char *layout, const char *variant, const char *options)
{
    if (!keyboard_requests())
        return false;
    livia_mode_manager_v1_set_keyboard(mode_manager, layout ? layout : "", variant ? variant : "",
                                       options ? options : "");
    return true;
}

bool compositor_keyboard_layout(unsigned index)
{
    if (!keyboard_requests())
        return false;
    livia_mode_manager_v1_set_layout(mode_manager, index);
    return true;
}

bool compositor_keyboard_numlock(bool on)
{
    if (!keyboard_requests())
        return false;
    livia_mode_manager_v1_set_numlock(mode_manager, on);
    return true;
}

static void set_number(lua_State *L, const char *key, double value)
{
    lua_pushnumber(L, value);
    lua_setfield(L, -2, key);
}

static void set_integer(lua_State *L, const char *key, int value)
{
    lua_pushinteger(L, value);
    lua_setfield(L, -2, key);
}

static void set_string(lua_State *L, const char *key, const char *value)
{
    if (!value)
        return;
    lua_pushstring(L, value);
    lua_setfield(L, -2, key);
}

/* compositor.displays(): every output, on or off, in the compositor's
   order: { name, description, make, model, enabled, width, height,
   refresh (Hz), scale, x, y, transform (0 to 7, as wl_output's),
   physical_width, physical_height (mm), modes = { { width, height,
   refresh, preferred } } }; nil before the compositor has said, or where
   it doesn't say. */
static int compositor_displays(lua_State *L)
{
    script_reads(L, WATCH_COMPOSITOR);
    if (!displays.manager || !displays.ready) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    int index = 0;
    struct display *display;
    wl_list_for_each(display, &displays.heads, link) {
        lua_newtable(L);
        set_string(L, "name", display->name);
        set_string(L, "description", display->description);
        set_string(L, "make", display->make);
        set_string(L, "model", display->model);
        set_bool(L, "enabled", display->enabled);
        if (display->current) {
            set_integer(L, "width", display->current->width);
            set_integer(L, "height", display->current->height);
            set_number(L, "refresh", display->current->refresh / 1000.0);
        }
        set_number(L, "scale", display->scale);
        set_integer(L, "x", display->x);
        set_integer(L, "y", display->y);
        set_integer(L, "transform", display->transform);
        set_integer(L, "physical_width", display->physical_width);
        set_integer(L, "physical_height", display->physical_height);
        lua_newtable(L);
        int m = 0;
        struct display_mode *mode;
        wl_list_for_each(mode, &display->modes, link) {
            lua_createtable(L, 0, 4);
            set_integer(L, "width", mode->width);
            set_integer(L, "height", mode->height);
            set_number(L, "refresh", mode->refresh / 1000.0);
            set_bool(L, "preferred", mode->preferred);
            lua_rawseti(L, -2, ++m);
        }
        lua_setfield(L, -2, "modes");
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

void compositor_lua(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"workspaces", compositor_workspaces}, {"window", compositor_window},
        {"layout", compositor_layout},         {"focused", compositor_focused},
        {"available", compositor_available},   {"view", compositor_view},
        {"toggle_view", compositor_toggle_view}, {"move_window", compositor_move_window},
        {"set_layout", compositor_set_layout}, {"mode", compositor_mode},
        {"set_mode", compositor_set_mode},     {"windows", compositor_windows},
        {"focus", compositor_focus},           {"minimize", compositor_minimize},
        {"restore", compositor_restore},       {"close", compositor_close},
        {"capture", compositor_capture},       {"release_captures", compositor_release_captures},
        {"can_capture", compositor_can_capture}, {"displays", compositor_displays},
        {NULL, NULL},
    };
    luaL_newlib(L, functions);
    lua_setglobal(L, "compositor");
}
