/* livia-mode-v1: the desktop's mode, floating or tiling, for callia to show
   and switch, and since version 2 the windows asking for attention
   (protocols/livia-mode-v1.xml). */
#include "livia.h"

#include <wayland-server-core.h>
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

static const struct livia_mode_manager_v1_interface implementation = {.destroy = destroy, .set_mode = set_mode};

static void unbind(struct wl_resource *resource)
{
    wl_list_remove(wl_resource_get_link(resource));
}

static uint32_t current(void)
{
    return livia.tiling ? LIVIA_MODE_MANAGER_V1_MODE_TILING : LIVIA_MODE_MANAGER_V1_MODE_FLOATING;
}

/* WINDOW's urgency, to RESOURCE's client, through its own handle for it. */
static void send_urgent(struct wl_resource *resource, struct window *window)
{
    if (wl_resource_get_version(resource) < LIVIA_MODE_MANAGER_V1_URGENT_SINCE_VERSION || !window->handle)
        return;
    struct wl_client *client = wl_resource_get_client(resource);
    struct wl_resource *handle;
    wl_resource_for_each(handle, &window->handle->resources) {
        if (wl_resource_get_client(handle) == client) {
            livia_mode_manager_v1_send_urgent(resource, handle, window->urgent);
            return;
        }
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
    wl_list_for_each(window, &livia.windows, link) {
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
    return wl_global_create(livia.display, &livia_mode_manager_v1_interface, 2, NULL, bind) != NULL;
}
