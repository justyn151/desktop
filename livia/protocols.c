/* The desktop's protocols beyond windows: what shot, clip, callia, lock's
   idle daemon, wlr-randr and the portals talk to. Most are one call; the
   scene does the work for viewporter, presentation time, fractional scale,
   gamma and DRM syncobj. The rest: output configuration and power, idle
   inhibit, cursor shapes and activation. */
#define _GNU_SOURCE
#include "livia.h"

#include <stdlib.h>
#include <string.h>
#include <wlr/backend.h>
#include <wlr/backend/wayland.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_output_swapchain_manager.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_shell.h>

#define LISTEN(signal, listener, handler) ((listener)->notify = (handler), wl_signal_add((signal), (listener)))

static struct {
    struct wlr_idle_notifier_v1 *idle;
    struct wlr_idle_inhibit_manager_v1 *inhibit;
    struct wlr_output_manager_v1 *outputs;
    struct wlr_output_power_manager_v1 *power;
    struct wlr_cursor_shape_manager_v1 *cursor_shape;
    struct wlr_xdg_activation_v1 *activation;
    struct wl_listener new_inhibitor, apply, test, set_power, set_shape, activate;
} p;

/* Idle: input is activity; a visible surface's inhibitor (a video playing)
   keeps the screen on. */

void protocols_activity(void)
{
    if (p.idle)
        wlr_idle_notifier_v1_notify_activity(p.idle, livia.seat);
}

struct inhibitor {
    struct wlr_idle_inhibitor_v1 *wlr;
    struct wl_listener destroy;
};

static void idle_check(struct wlr_idle_inhibitor_v1 *leaving)
{
    bool inhibited = false;
    struct wlr_idle_inhibitor_v1 *inhibitor;
    wl_list_for_each(inhibitor, &p.inhibit->inhibitors, link) {
        if (inhibitor != leaving && window_surface_visible(inhibitor->surface)) {
            inhibited = true;
            break;
        }
    }
    wlr_idle_notifier_v1_set_inhibited(p.idle, inhibited);
}

/* After what's shown changed: tags, minimize, map. */
void protocols_idle_check(void)
{
    if (p.inhibit)
        idle_check(NULL);
}

static void inhibitor_destroy(struct wl_listener *listener, void *data)
{
    struct inhibitor *inhibitor = wl_container_of(listener, inhibitor, destroy);
    idle_check(inhibitor->wlr);
    wl_list_remove(&inhibitor->destroy.link);
    free(inhibitor);
}

static void new_inhibitor(struct wl_listener *listener, void *data)
{
    struct inhibitor *inhibitor = calloc(1, sizeof *inhibitor);
    if (!inhibitor)
        return;
    inhibitor->wlr = data;
    LISTEN(&inhibitor->wlr->events.destroy, &inhibitor->destroy, inhibitor_destroy);
    idle_check(NULL);
}

/* Output configuration (wlr-randr, the display settings): applied to all
   outputs at once, or only tested. */

void protocols_outputs_changed(void)
{
    if (!p.outputs)
        return;
    struct wlr_output_configuration_v1 *config = wlr_output_configuration_v1_create();
    if (!config)
        return;
    struct output *output;
    wl_list_for_each(output, &livia.outputs, link) {
        struct wlr_output_configuration_head_v1 *head =
            wlr_output_configuration_head_v1_create(config, output->wlr_output);
        if (!head)
            continue;
        struct wlr_box box;
        wlr_output_layout_get_box(livia.layout, output->wlr_output, &box);
        head->state.enabled = output->wlr_output->enabled && !wlr_box_empty(&box);
        head->state.x = box.x, head->state.y = box.y;
    }
    wlr_output_manager_v1_set_configuration(p.outputs, config);
}

static void apply_or_test(struct wlr_output_configuration_v1 *config, bool test)
{
    size_t count = 0;
    struct wlr_backend_output_state *states = wlr_output_configuration_v1_build_state(config, &count);
    bool ok = false;
    if (!states) {
        wlr_output_configuration_v1_send_failed(config);
        wlr_output_configuration_v1_destroy(config);
        return;
    }
    /* An output turned on without a mode gets its preferred one. */
    for (size_t i = 0; i < count; ++i) {
        struct wlr_output_state *state = &states[i].base;
        if (state->enabled && state->mode_type == WLR_OUTPUT_STATE_MODE_CUSTOM && !state->custom_mode.width &&
            !state->custom_mode.height)
            wlr_output_state_set_mode(state, wlr_output_preferred_mode(states[i].output));
    }
    struct wlr_output_swapchain_manager swapchains;
    wlr_output_swapchain_manager_init(&swapchains, livia.backend);
    ok = wlr_output_swapchain_manager_prepare(&swapchains, states, count);
    if (ok && !test) {
        for (size_t i = 0; ok && i < count; ++i) {
            struct output *output = states[i].output->data;
            struct wlr_scene_output_state_options options = {
                .swapchain = wlr_output_swapchain_manager_get_swapchain(&swapchains, states[i].output),
            };
            ok = output && wlr_scene_output_build_state(output->scene_output, &states[i].base, &options);
        }
        ok = ok && wlr_backend_commit(livia.backend, states, count);
        if (ok) {
            wlr_output_swapchain_manager_apply(&swapchains);
            struct wlr_output_configuration_head_v1 *head;
            wl_list_for_each(head, &config->heads, link) {
                struct wlr_output *wlr_output = head->state.output;
                struct output *output = wlr_output->data;
                struct wlr_box box;
                wlr_output_layout_get_box(livia.layout, wlr_output, &box);
                if (!head->state.enabled) {
                    if (output)
                        layers_close(output);
                    wlr_output_layout_remove(livia.layout, wlr_output);
                } else if (wlr_box_empty(&box) || box.x != head->state.x || box.y != head->state.y) {
                    wlr_output_layout_add(livia.layout, wlr_output, head->state.x, head->state.y);
                }
            }
        }
    }
    wlr_output_swapchain_manager_finish(&swapchains);
    for (size_t i = 0; i < count; ++i)
        wlr_output_state_finish(&states[i].base);
    free(states);
    if (ok)
        wlr_output_configuration_v1_send_succeeded(config);
    else
        wlr_output_configuration_v1_send_failed(config);
    wlr_output_configuration_v1_destroy(config);
    protocols_outputs_changed();
}

static void outputs_apply(struct wl_listener *listener, void *data)
{
    apply_or_test(data, false);
}

static void outputs_test(struct wl_listener *listener, void *data)
{
    apply_or_test(data, true);
}

/* Output power (the idle daemon turning screens off): off keeps the output
   in the layout, so windows stay where they are. */
static void set_power(struct wl_listener *listener, void *data)
{
    struct wlr_output_power_v1_set_mode_event *event = data;
    struct wlr_output_state state;
    wlr_output_state_init(&state);
    bool on = event->mode == ZWLR_OUTPUT_POWER_V1_MODE_ON;
    wlr_output_state_set_enabled(&state, on);
    if (on && !event->output->current_mode)
        wlr_output_state_set_mode(&state, wlr_output_preferred_mode(event->output));
    wlr_output_commit_state(event->output, &state);
    wlr_output_state_finish(&state);
}

/* A cursor shape asked for by the client the pointer is over. */
static void set_shape(struct wl_listener *listener, void *data)
{
    struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;
    if (livia.grab.mode == GRAB_NONE && event->seat_client == livia.seat->pointer_state.focused_client)
        wlr_cursor_set_xcursor(livia.cursor, livia.cursor_manager, wlr_cursor_shape_v1_name(event->shape));
}

/* Activation: a window asking for focus. With a token from what the user
   just did (a key or click wlroots checked the serial of: a link clicked in
   deal, an app started from callia's launcher) it gets it, its tag shown;
   without one, it only asks for attention, in callia's taskbar. */
static void activate(struct wl_listener *listener, void *data)
{
    struct wlr_xdg_activation_v1_request_activate_event *event = data;
    struct window *window = window_from_surface(event->surface);
    if (!window || !window->mapped || livia.locked)
        return;
    if (event->token && event->token->seat)
        window_activate(window);
    else
        window_set_urgent(window, true);
}

void protocols_setup(void)
{
    struct wl_display *display = livia.display;
    wlr_viewporter_create(display);
    wlr_fractional_scale_manager_v1_create(display, 1);
    wlr_presentation_create(display, livia.backend, 2);
    wlr_single_pixel_buffer_manager_v1_create(display);
    wlr_scene_set_gamma_control_manager_v1(livia.scene, wlr_gamma_control_manager_v1_create(display));
    wlr_screencopy_manager_v1_create(display);
    wlr_ext_image_copy_capture_manager_v1_create(display, 1);
    wlr_ext_output_image_capture_source_manager_v1_create(display, 1);
    wlr_data_control_manager_v1_create(display);
    wlr_ext_data_control_manager_v1_create(display, 1);
    if (livia.renderer->features.timeline && livia.backend->features.timeline) {
        int fd = wlr_renderer_get_drm_fd(livia.renderer);
        if (fd >= 0)
            wlr_linux_drm_syncobj_manager_v1_create(display, 1, fd);
    }

    p.idle = wlr_idle_notifier_v1_create(display);
    p.inhibit = wlr_idle_inhibit_v1_create(display);
    if (p.inhibit)
        LISTEN(&p.inhibit->events.new_inhibitor, &p.new_inhibitor, new_inhibitor);
    if ((p.outputs = wlr_output_manager_v1_create(display))) {
        LISTEN(&p.outputs->events.apply, &p.apply, outputs_apply);
        LISTEN(&p.outputs->events.test, &p.test, outputs_test);
    }
    if ((p.power = wlr_output_power_manager_v1_create(display)))
        LISTEN(&p.power->events.set_mode, &p.set_power, set_power);
    if ((p.cursor_shape = wlr_cursor_shape_manager_v1_create(display, 1)))
        LISTEN(&p.cursor_shape->events.request_set_shape, &p.set_shape, set_shape);
    if ((p.activation = wlr_xdg_activation_v1_create(display)))
        LISTEN(&p.activation->events.request_activate, &p.activate, activate);
}

void protocols_finish(void)
{
    if (p.inhibit)
        wl_list_remove(&p.new_inhibitor.link);
    if (p.outputs) {
        wl_list_remove(&p.apply.link);
        wl_list_remove(&p.test.link);
    }
    if (p.power)
        wl_list_remove(&p.set_power.link);
    if (p.cursor_shape)
        wl_list_remove(&p.set_shape.link);
    if (p.activation)
        wl_list_remove(&p.activate.link);
    memset(&p, 0, sizeof p);
}
