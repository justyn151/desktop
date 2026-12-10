/* livia-mode-v1: the desktop's mode, floating or tiling, for callia to show
   and switch, since version 2 the windows asking for attention, and since
   version 3 each window's ext-foreign-toplevel-list identifier, for
   capturing it, since version 4 the greeter's keyboard, and since
   version 5 whether windows cover a layer surface (callia's dock hiding
   while one is over it), and since version 6 each window's workspace and
   whether it floats, with a request to move it (callia's workspaces)
   (protocols/livia-mode-v1.xml). */
#include "livia.h"

#include <stdlib.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>

#include "livia-mode-v1-protocol.h"

static struct wl_list resources = {&resources, &resources};

/* livia_cover_v1: a layer surface followed for windows over it. */
struct cover {
    struct wl_list link; /* covers */
    struct wl_resource *resource;
    struct wlr_surface *surface; /* NULL once it's gone. */
    struct wl_listener surface_destroy;
    int sent; /* The last covered sent; -1 for none yet. */
};
static struct wl_list covers = {&covers, &covers};

static void destroy(struct wl_client *client, struct wl_resource *resource)
{
    wl_resource_destroy(resource);
}

static void set_mode(struct wl_client *client, struct wl_resource *resource, uint32_t mode)
{
    if (mode <= LIVIA_MODE_MANAGER_V1_MODE_TILING && !livia.locked)
        window_set_mode(mode == LIVIA_MODE_MANAGER_V1_MODE_TILING);
}

/* The keyboard: the login screen's to set, never a session client's. */
static void set_keyboard(struct wl_client *client, struct wl_resource *resource, const char *layout,
                         const char *variant, const char *options)
{
    if (livia.greeter)
        input_set_keymap(layout, variant, options);
}

static void set_layout(struct wl_client *client, struct wl_resource *resource, uint32_t index)
{
    if (livia.greeter)
        input_set_layout(index);
}

static void set_numlock(struct wl_client *client, struct wl_resource *resource, uint32_t on)
{
    if (livia.greeter)
        input_set_numlock(on != 0);
}

static void cover_destroy(struct wl_client *client, struct wl_resource *resource)
{
    wl_resource_destroy(resource);
}

static const struct livia_cover_v1_interface cover_implementation = {.destroy = cover_destroy};

static void cover_forget_surface(struct cover *cover)
{
    if (!cover->surface)
        return;
    wl_list_remove(&cover->surface_destroy.link);
    cover->surface = NULL;
}

static void cover_surface_gone(struct wl_listener *listener, void *data)
{
    struct cover *cover = wl_container_of(listener, cover, surface_destroy);
    cover_forget_surface(cover);
}

static void cover_unbind(struct wl_resource *resource)
{
    struct cover *cover = wl_resource_get_user_data(resource);
    cover_forget_surface(cover);
    wl_list_remove(&cover->link);
    free(cover);
}

/* Only the client's own layer surface is followed; another surface gets a
   cover that never says anything. */
static void get_cover(struct wl_client *client, struct wl_resource *resource, uint32_t id,
                      struct wl_resource *surface_resource)
{
    struct cover *cover = calloc(1, sizeof *cover);
    if (!cover) {
        wl_client_post_no_memory(client);
        return;
    }
    cover->resource = wl_resource_create(client, &livia_cover_v1_interface, wl_resource_get_version(resource), id);
    if (!cover->resource) {
        free(cover);
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(cover->resource, &cover_implementation, cover, cover_unbind);
    wl_list_insert(&covers, &cover->link);
    cover->sent = -1;
    struct wlr_surface *surface = wlr_surface_from_resource(surface_resource);
    if (wlr_layer_surface_v1_try_from_wlr_surface(surface)) {
        cover->surface = surface;
        cover->surface_destroy.notify = cover_surface_gone;
        wl_signal_add(&surface->events.destroy, &cover->surface_destroy);
    }
    mode_covers();
}

/* Each cover told when what's over its surface changed: called on every
   frame, a few rectangles each. */
void mode_covers(void)
{
    struct cover *cover;
    wl_list_for_each(cover, &covers, link) {
        struct wlr_box box;
        if (!cover->surface || !layer_box(cover->surface, &box))
            continue;
        int covered = window_covers(&box);
        if (covered != cover->sent) {
            cover->sent = covered;
            livia_cover_v1_send_covered(cover->resource, (uint32_t)covered);
        }
    }
}

/* The window a client's handle names: its own handle, from its foreign
   toplevel manager. */
static struct window *window_of_handle(struct wl_resource *handle)
{
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (!window->mapped || !window->handle)
            continue;
        struct wl_resource *resource;
        wl_resource_for_each(resource, &window->handle->resources) {
            if (resource == handle)
                return window;
        }
    }
    return NULL;
}

static void set_workspace(struct wl_client *client, struct wl_resource *resource, struct wl_resource *handle,
                          uint32_t workspace)
{
    struct window *window = handle ? window_of_handle(handle) : NULL;
    if (window && workspace < TAG_COUNT && !livia.locked && !livia.greeter)
        window_tag(window, (int)workspace);
}

static const struct livia_mode_manager_v1_interface implementation = {
    .destroy = destroy, .set_mode = set_mode, .set_keyboard = set_keyboard, .set_layout = set_layout,
    .set_numlock = set_numlock, .get_cover = get_cover, .set_workspace = set_workspace};

static void unbind(struct wl_resource *resource)
{
    wl_list_remove(wl_resource_get_link(resource));
}

static uint32_t current(void)
{
    return livia.tiling ? LIVIA_MODE_MANAGER_V1_MODE_TILING : LIVIA_MODE_MANAGER_V1_MODE_FLOATING;
}

/* RESOURCE's client's own handle for WINDOW, or NULL. */
static struct wl_resource *client_handle(struct wl_resource *resource, struct window *window)
{
    if (!window->handle)
        return NULL;
    struct wl_client *client = wl_resource_get_client(resource);
    struct wl_resource *handle;
    wl_resource_for_each(handle, &window->handle->resources) {
        if (wl_resource_get_client(handle) == client)
            return handle;
    }
    return NULL;
}

/* WINDOW's urgency, to RESOURCE's client, through its own handle for it. */
static void send_urgent(struct wl_resource *resource, struct window *window)
{
    if (wl_resource_get_version(resource) < LIVIA_MODE_MANAGER_V1_URGENT_SINCE_VERSION)
        return;
    struct wl_resource *handle = client_handle(resource, window);
    if (handle)
        livia_mode_manager_v1_send_urgent(resource, handle, window->urgent);
}

static void send_identifier(struct wl_resource *resource, struct window *window)
{
    if (wl_resource_get_version(resource) < LIVIA_MODE_MANAGER_V1_IDENTIFIER_SINCE_VERSION || !window->ext_handle)
        return;
    struct wl_resource *handle = client_handle(resource, window);
    if (handle)
        livia_mode_manager_v1_send_identifier(resource, handle, window->ext_handle->identifier);
}

/* A window's workspace: its tag's index from 0. */
static uint32_t window_workspace(const struct window *window)
{
    for (uint32_t tag = 0; tag < TAG_COUNT; ++tag)
        if (window->tags & (1u << tag))
            return tag;
    return 0;
}

static void send_place(struct wl_resource *resource, struct window *window)
{
    if (wl_resource_get_version(resource) < LIVIA_MODE_MANAGER_V1_PLACE_SINCE_VERSION)
        return;
    struct wl_resource *handle = client_handle(resource, window);
    if (handle)
        livia_mode_manager_v1_send_place(resource, handle, window_workspace(window), !window_tiled(window));
}

/* A window in the list now: its identifier and place to every client. */
void mode_window_added(struct window *window)
{
    window->placed_workspace = (int)window_workspace(window);
    window->placed_floating = !window_tiled(window);
    struct wl_resource *resource;
    wl_resource_for_each(resource, &resources) {
        send_identifier(resource, window);
        send_place(resource, window);
    }
}

/* Every window's place, to every client, where it changed: called with the
   window list's sync. */
void mode_places(void)
{
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        if (!window->mapped || !window->handle)
            continue;
        int workspace = (int)window_workspace(window), floating = !window_tiled(window);
        if (workspace == window->placed_workspace && floating == window->placed_floating)
            continue;
        window->placed_workspace = workspace;
        window->placed_floating = floating;
        struct wl_resource *resource;
        wl_resource_for_each(resource, &resources) send_place(resource, window);
    }
}

void mode_urgent(struct window *window)
{
    struct wl_resource *resource;
    wl_resource_for_each(resource, &resources) send_urgent(resource, window);
}

static void bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
    struct wl_resource *resource = wl_resource_create(client, &livia_mode_manager_v1_interface, (int)version, id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &implementation, NULL, unbind);
    wl_list_insert(&resources, wl_resource_get_link(resource));
    livia_mode_manager_v1_send_mode(resource, current());
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) { /* The most recently focused first. */
        send_identifier(resource, window);
        if (window->mapped)
            send_place(resource, window);
        if (window->urgent)
            send_urgent(resource, window);
    }
}

void mode_changed(void)
{
    struct wl_resource *resource;
    wl_resource_for_each(resource, &resources) livia_mode_manager_v1_send_mode(resource, current());
}

bool mode_setup(void)
{
    return wl_global_create(livia.display, &livia_mode_manager_v1_interface, 6, NULL, bind) != NULL;
}
