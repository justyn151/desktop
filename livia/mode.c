/* livia-mode-v1: the desktop's mode, floating or tiling, for callia to show
   and switch (protocols/livia-mode-v1.xml). */
#include "livia.h"

#include <wayland-server-core.h>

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
}

void mode_changed(void)
{
    struct wl_resource *resource;
    wl_resource_for_each(resource, &resources) livia_mode_manager_v1_send_mode(resource, current());
}

bool mode_setup(void)
{
    return wl_global_create(livia.display, &livia_mode_manager_v1_interface, 1, NULL, bind) != NULL;
}
