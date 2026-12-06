/* livia-mode-v1: the desktop's mode, floating or tiling, for callia to show
   and switch, since version 2 the windows asking for attention, and since
   version 3 each window's ext-foreign-toplevel-list identifier, for
   capturing it, and since version 4 the greeter's keyboard
   (protocols/livia-mode-v1.xml). */
#include "livia.h"

#include <wayland-server-core.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>

#include "livia-mode-v1-protocol.h"

static struct wl_list resources = {&resources, &resources};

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

static const struct livia_mode_manager_v1_interface implementation = {
    .destroy = destroy, .set_mode = set_mode, .set_keyboard = set_keyboard, .set_layout = set_layout,
    .set_numlock = set_numlock};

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

/* A window in the list now: its identifier to every client. */
void mode_window_added(struct window *window)
{
    struct wl_resource *resource;
    wl_resource_for_each(resource, &resources) send_identifier(resource, window);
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
    return wl_global_create(livia.display, &livia_mode_manager_v1_interface, 4, NULL, bind) != NULL;
}
