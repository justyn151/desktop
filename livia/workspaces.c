/* Workspaces for callia and others: livia's nine tags, one view for the
   whole desktop, through two protocols kept in step.

   dwl-ipc-unstable-v2, the stopgap: callia's dwl backend reads it unchanged,
   with each tag's window count and the focused window's title, app ID and
   state. The same status goes to every output, since tags aren't per output.

   ext-workspace-v1, the standard: the nine as workspaces in one group over
   every output, the shown one active; activating one shows it. It carries
   no window counts or titles, so callia's backend over it waits for 0.8's
   window list (foreign toplevels). */
#define _GNU_SOURCE
#include "livia.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_ext_workspace_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_xdg_shell.h>

#include "dwl-ipc-unstable-v2-protocol.h"

#define LISTEN(signal, listener, handler) ((listener)->notify = (handler), wl_signal_add((signal), (listener)))
#define IPC_VERSION 2

struct ipc_output {
    struct wl_list link; /* w.ipc_outputs */
    struct wl_resource *resource;
    struct wlr_output *output; /* NULL once it's gone. */
};

static struct {
    struct wl_global *ipc;
    struct wl_list ipc_outputs;
    struct wlr_ext_workspace_manager_v1 *manager;
    struct wlr_ext_workspace_group_handle_v1 *group;
    struct wlr_ext_workspace_handle_v1 *workspaces[TAG_COUNT];
    struct wl_listener commit;
    struct wl_event_source *idle; /* A status to send, after what changed. */
    struct wlr_output *pointer_output;
} w = {.ipc_outputs = {&w.ipc_outputs, &w.ipc_outputs}};

/* The output that counts as focused: the focused window's, or the pointer's. */
static struct wlr_output *active_output(void)
{
    struct window *focused = window_focused();
    if (focused && focused->mapped) {
        struct wlr_box box = window_target(focused);
        return output_at(box.x + box.width / 2.0, box.y + box.height / 2.0);
    }
    return output_at(livia.cursor->x, livia.cursor->y);
}

/* At most size bytes with its terminator, cut on a UTF-8 boundary. */
static void ipc_text(char *out, size_t size, const char *text)
{
    size_t length = text ? strnlen(text, size) : 0;
    if (length == size) {
        --length;
        while (length && ((unsigned char)text[length] & 0xc0) == 0x80)
            --length;
    }
    if (length)
        memcpy(out, text, length);
    out[length] = 0;
}

/* The tags with a window asking for attention. */
static uint32_t urgent_tags(void)
{
    uint32_t tags = 0;
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (window->mapped && window->urgent)
            tags |= window->tags;
    }
    return tags;
}

static void ipc_send(struct ipc_output *ipc, struct wlr_output *active)
{
    struct window *focused = window_focused(), *window;
    if (focused && (!focused->mapped || focused->minimized))
        focused = NULL;
    zdwl_ipc_output_v2_send_active(ipc->resource, ipc->output == active);
    for (uint32_t tag = 0; tag < TAG_COUNT; ++tag) {
        uint32_t bit = 1u << tag, count = 0;
        wl_list_for_each(window, &livia.windows, link) {
            if (window->mapped && (window->tags & bit))
                ++count;
        }
        zdwl_ipc_output_v2_send_tag(ipc->resource, tag,
                                    (livia.tags & bit ? ZDWL_IPC_OUTPUT_V2_TAG_STATE_ACTIVE : 0) |
                                        (urgent_tags() & bit ? ZDWL_IPC_OUTPUT_V2_TAG_STATE_URGENT : 0),
                                    count,
                                    focused && (focused->tags & bit));
    }
    char title[4000], app_id[256];
    ipc_text(title, sizeof title, focused ? window_title(focused) : NULL);
    ipc_text(app_id, sizeof app_id, focused ? window_app_id(focused) : NULL);
    zdwl_ipc_output_v2_send_layout(ipc->resource, livia.tiling ? 1 : 0);
    zdwl_ipc_output_v2_send_title(ipc->resource, title);
    zdwl_ipc_output_v2_send_appid(ipc->resource, app_id);
    zdwl_ipc_output_v2_send_layout_symbol(ipc->resource, livia.tiling ? "[]=" : "><>");
    if (wl_resource_get_version(ipc->resource) >= ZDWL_IPC_OUTPUT_V2_FULLSCREEN_SINCE_VERSION)
        zdwl_ipc_output_v2_send_fullscreen(ipc->resource, focused && focused->fullscreen);
    if (wl_resource_get_version(ipc->resource) >= ZDWL_IPC_OUTPUT_V2_FLOATING_SINCE_VERSION)
        zdwl_ipc_output_v2_send_floating(ipc->resource, focused && !window_tiled(focused));
    if (wl_resource_get_version(ipc->resource) >= ZDWL_IPC_OUTPUT_V2_FOCUSED_GEOMETRY_SINCE_VERSION) {
        struct wlr_box box = focused ? window_target(focused) : (struct wlr_box){0};
        zdwl_ipc_output_v2_send_focused_geometry(ipc->resource, box.x, box.y, box.width, box.height);
    }
    zdwl_ipc_output_v2_send_frame(ipc->resource);
}

static void send_all(void *data)
{
    w.idle = NULL;
    struct wlr_output *active = active_output();
    struct ipc_output *ipc;
    wl_list_for_each(ipc, &w.ipc_outputs, link) {
        if (ipc->output)
            ipc_send(ipc, active);
    }
    uint32_t urgent = urgent_tags();
    for (int i = 0; i < TAG_COUNT; ++i) {
        if (w.workspaces[i]) {
            wlr_ext_workspace_handle_v1_set_active(w.workspaces[i], livia.tags & (1u << i));
            wlr_ext_workspace_handle_v1_set_urgent(w.workspaces[i], urgent & (1u << i));
        }
    }
    toplevels_sync();
}

/* Something the status shows changed: sent once the event loop is idle, so a
   burst of changes is one status. */
void workspaces_changed(void)
{
    if (!w.idle && livia.loop)
        w.idle = wl_event_loop_add_idle(livia.loop, send_all, NULL);
}

/* The pointer moved: with no window focused, the output it's on is the
   active one. */
void workspaces_pointer_moved(void)
{
    struct wlr_output *output = output_at(livia.cursor->x, livia.cursor->y);
    if (output != w.pointer_output) {
        w.pointer_output = output;
        workspaces_changed();
    }
}

/* dwl-ipc requests */

static void ipc_release(struct wl_client *client, struct wl_resource *resource)
{
    wl_resource_destroy(resource);
}

static void ipc_output_destroy(struct wl_resource *resource)
{
    struct ipc_output *ipc = wl_resource_get_user_data(resource);
    wl_list_remove(&ipc->link);
    free(ipc);
}

static int lowest_tag(uint32_t mask)
{
    for (int tag = 0; tag < TAG_COUNT; ++tag)
        if (mask & (1u << tag))
            return tag;
    return -1;
}

/* One tag is shown at a time: of several, the lowest. */
static void ipc_set_tags(struct wl_client *client, struct wl_resource *resource, uint32_t mask, uint32_t toggle)
{
    int tag = lowest_tag(mask);
    if (tag >= 0 && !livia.locked)
        window_view(tag);
}

static void ipc_set_client_tags(struct wl_client *client, struct wl_resource *resource, uint32_t and_tags,
                                uint32_t xor_tags)
{
    struct window *window = window_focused();
    if (!window || !window->mapped || livia.locked)
        return;
    int tag = lowest_tag((window->tags & and_tags) ^ xor_tags);
    if (tag >= 0)
        window_tag(window, tag);
}

/* The two layouts are the two modes: floating, then tiling. */
static void ipc_set_layout(struct wl_client *client, struct wl_resource *resource, uint32_t index)
{
    if (index <= 1 && !livia.locked)
        window_set_mode(index == 1);
}

static const struct zdwl_ipc_output_v2_interface ipc_output_impl = {
    .release = ipc_release,
    .set_tags = ipc_set_tags,
    .set_layout = ipc_set_layout,
    .set_client_tags = ipc_set_client_tags,
};

static void ipc_get_output(struct wl_client *client, struct wl_resource *resource, uint32_t id,
                           struct wl_resource *output)
{
    struct wl_resource *ipc_resource =
        wl_resource_create(client, &zdwl_ipc_output_v2_interface, wl_resource_get_version(resource), id);
    struct ipc_output *ipc = ipc_resource ? calloc(1, sizeof *ipc) : NULL;
    if (!ipc) {
        if (ipc_resource)
            wl_resource_destroy(ipc_resource);
        wl_client_post_no_memory(client);
        return;
    }
    ipc->resource = ipc_resource;
    ipc->output = wlr_output_from_resource(output);
    wl_list_insert(&w.ipc_outputs, &ipc->link);
    wl_resource_set_implementation(ipc_resource, &ipc_output_impl, ipc, ipc_output_destroy);
    if (ipc->output)
        ipc_send(ipc, active_output());
}

static const struct zdwl_ipc_manager_v2_interface ipc_manager_impl = {
    .release = ipc_release,
    .get_output = ipc_get_output,
};

static void ipc_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
    struct wl_resource *resource = wl_resource_create(client, &zdwl_ipc_manager_v2_interface, version, id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &ipc_manager_impl, NULL, NULL);
    zdwl_ipc_manager_v2_send_tags(resource, TAG_COUNT);
    zdwl_ipc_manager_v2_send_layout(resource, "><>");
    zdwl_ipc_manager_v2_send_layout(resource, "[]=");
}

/* An output gone: its IPC objects stay, silent, until the client lets go. */
void workspaces_output_gone(struct wlr_output *output)
{
    struct ipc_output *ipc;
    wl_list_for_each(ipc, &w.ipc_outputs, link) {
        if (ipc->output == output)
            ipc->output = NULL;
    }
    if (w.pointer_output == output)
        w.pointer_output = NULL;
    if (w.group)
        wlr_ext_workspace_group_handle_v1_output_leave(w.group, output);
}

void workspaces_output_new(struct wlr_output *output)
{
    if (w.group)
        wlr_ext_workspace_group_handle_v1_output_enter(w.group, output);
    workspaces_changed();
}

/* ext-workspace requests: activating a workspace shows its tag. */
static void ext_commit(struct wl_listener *listener, void *data)
{
    struct wlr_ext_workspace_v1_commit_event *event = data;
    struct wlr_ext_workspace_v1_request *request;
    wl_list_for_each(request, event->requests, link) {
        if (request->type != WLR_EXT_WORKSPACE_V1_REQUEST_ACTIVATE || !request->activate.workspace ||
            livia.locked)
            continue;
        for (int i = 0; i < TAG_COUNT; ++i) {
            if (w.workspaces[i] == request->activate.workspace)
                window_view(i);
        }
    }
}

bool workspaces_setup(void)
{
    if (!(w.ipc = wl_global_create(livia.display, &zdwl_ipc_manager_v2_interface, IPC_VERSION, NULL, ipc_bind)))
        return false;
    if (!(w.manager = wlr_ext_workspace_manager_v1_create(livia.display, 1)) ||
        !(w.group = wlr_ext_workspace_group_handle_v1_create(w.manager, 0)))
        return false;
    for (int i = 0; i < TAG_COUNT; ++i) {
        char name[12];
        snprintf(name, sizeof name, "%d", i + 1);
        uint32_t coordinate = (uint32_t)i;
        if (!(w.workspaces[i] = wlr_ext_workspace_handle_v1_create(w.manager, name,
                                                                   EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE)))
            return false;
        wlr_ext_workspace_handle_v1_set_name(w.workspaces[i], name);
        wlr_ext_workspace_handle_v1_set_coordinates(w.workspaces[i], &coordinate, 1);
        wlr_ext_workspace_handle_v1_set_group(w.workspaces[i], w.group);
        wlr_ext_workspace_handle_v1_set_active(w.workspaces[i], livia.tags & (1u << i));
    }
    LISTEN(&w.manager->events.commit, &w.commit, ext_commit);
    return true;
}

void workspaces_finish(void)
{
    if (w.idle)
        wl_event_source_remove(w.idle);
    w.idle = NULL;
    if (w.manager)
        wl_list_remove(&w.commit.link);
    w.manager = NULL;
    w.group = NULL;
    memset(w.workspaces, 0, sizeof w.workspaces);
}
