/* probe: livia's test client.

   probe window NAME [W H [MINW MINH]] [move] [deco|csd]
                             a window of that size (app ID and title NAME),
                             at least MINW by MINH; with move, a left press
                             asks livia to move it, as a title bar does;
                             with deco it asks for livia's title bar, with
                             csd for none (xdg-decoration); with activate,
                             SIGUSR1 has it ask for focus (xdg-activation)
                             with a token from no input, with
                             activate=serial one from the last input it had,
                             printing what happens to it, one line each:
                             output W H, configure W H activated|inactive
                             [maximized] [fullscreen], decoration
                             server|client,
                             focus, unfocus, key CODE pressed|released,
                             pointer X Y, button CODE pressed|released, close
   probe layer NAME LAYER ANCHOR SIZE EXCLUSIVE [KEYBOARD [popup]]
                             a layer surface in background, bottom, top or
                             overlay, along the top, bottom, left or right
                             edge SIZE thick (or centred, SIZE square), with
                             that exclusive zone and keyboard none,
                             exclusive or on_demand; printing configure W H
                             and what a window prints; with popup, an xdg
                             popup on it as callia's menus are, printing
                             popup configure W H once it's mapped
   probe lock                lock the session, with a surface on the first
                             output, printing locked, configure W H and what
                             a window prints; Escape unlocks
   probe workspaces          the workspaces as callia reads them
                             (ext-workspace-v1, the window list and
                             livia-mode-v1's place): "ws A=SHOWN O=OCCUPIED
                             TITLE" as it changes, the workspaces as digits,
                             the focused window's title
   probe mode [MODE]         livia's mode, "mode floating" or "mode tiling" as
                             it changes; MODE (floating, tiling) asked for
   probe toplevels [ACTION TITLE]
                             the window list (foreign toplevel management):
                             "toplevel TITLE", then "state TITLE [activated]
                             [minimized] [maximized] [fullscreen]" as it
                             changes, "urgent TITLE 1|0" (livia-mode-v1) and
                             "closed TITLE", "place TITLE WORKSPACE
                             floating|tiled" (livia-mode-v1); with ACTION
                             (activate, minimize, restore, close,
                             workspace N) asked of TITLE's window, then it
                             exits
   probe globals             print the globals, "global NAME VERSION" each
   probe input               read commands from stdin and send them through
                             a virtual keyboard and pointer, in the first
                             output's pixels (printed first, as output W H):
                             move X Y, press|release|click
                             left|right, wheel N (notches, negative up),
                             key [MODS+]KEY (mods: super, alt,
                             ctrl, shift), down KEY and up KEY (held), and
                             wait MS. Prints "ok" after
                             each, once livia has had it. */
#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "livia-mode-v1-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;
static struct wl_seat *seat;
static struct wl_output *output;
static struct zwp_virtual_keyboard_manager_v1 *keyboard_manager;
static struct zwlr_virtual_pointer_manager_v1 *pointer_manager;
static struct zxdg_decoration_manager_v1 *decoration_manager;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct ext_session_lock_manager_v1 *lock_manager;
static struct ext_workspace_manager_v1 *workspace_manager;
static uint32_t mode_version = 2; /* 6 for the window list's places. */
static struct zwp_pointer_constraints_v1 *constraints;
static struct livia_mode_manager_v1 *mode_manager;
static struct zwp_relative_pointer_manager_v1 *relative_manager;
static struct zwlr_foreign_toplevel_manager_v1 *toplevel_manager;
static struct xdg_activation_v1 *activation;
static uint32_t last_serial; /* The last input event's, for activate=serial. */
static bool lock_pointer; /* "lock": the pointer locked to the window, relative motion printed. */
static struct ext_session_lock_v1 *session_lock; /* probe lock: Escape unlocks. */
static const char *name = "probe";
static bool running = true;

static void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    printf("%s ", name);
    vprintf(format, args);
    putchar('\n');
    fflush(stdout);
    va_end(args);
}

static void wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial)
{
    xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {.ping = wm_base_ping};

static void output_geometry(void *data, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                            int32_t subpixel, const char *make, const char *model, int32_t transform)
{
}

static int output_w, output_h;

static void output_mode(void *data, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh)
{
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        output_w = w, output_h = h;
        say("output %d %d", w, h);
    }
}

static void output_done(void *data, struct wl_output *o)
{
}

static void output_scale(void *data, struct wl_output *o, int32_t factor)
{
    say("scale %d", factor);
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry, .mode = output_mode, .done = output_done, .scale = output_scale};

static bool list_globals;

static void registry_global(void *data, struct wl_registry *registry, uint32_t id, const char *interface,
                            uint32_t version)
{
    if (list_globals)
        printf("global %s %u\n", interface, version);
    if (strcmp(interface, wl_compositor_interface.name) == 0)
        compositor = wl_registry_bind(registry, id, &wl_compositor_interface, 4);
    else if (strcmp(interface, wl_shm_interface.name) == 0)
        shm = wl_registry_bind(registry, id, &wl_shm_interface, 1);
    else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        wm_base = wl_registry_bind(registry, id, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(wm_base, &wm_base_listener, NULL);
    } else if (strcmp(interface, wl_seat_interface.name) == 0)
        seat = wl_registry_bind(registry, id, &wl_seat_interface, 4); /* repeat_info; no frame or axis_* events. */
    else if (strcmp(interface, wl_output_interface.name) == 0 && !output)
        output = wl_registry_bind(registry, id, &wl_output_interface, 2);
    else if (strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name) == 0)
        keyboard_manager = wl_registry_bind(registry, id, &zwp_virtual_keyboard_manager_v1_interface, 1);
    else if (strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0)
        pointer_manager = wl_registry_bind(registry, id, &zwlr_virtual_pointer_manager_v1_interface, 1);
    else if (strcmp(interface, zxdg_decoration_manager_v1_interface.name) == 0)
        decoration_manager = wl_registry_bind(registry, id, &zxdg_decoration_manager_v1_interface, 1);
    else if (strcmp(interface, livia_mode_manager_v1_interface.name) == 0)
        mode_manager = wl_registry_bind(registry, id, &livia_mode_manager_v1_interface,
                                        version < mode_version ? version : mode_version);
    else if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0)
        toplevel_manager = wl_registry_bind(registry, id, &zwlr_foreign_toplevel_manager_v1_interface, 3);
    else if (strcmp(interface, xdg_activation_v1_interface.name) == 0)
        activation = wl_registry_bind(registry, id, &xdg_activation_v1_interface, 1);
    else if (strcmp(interface, zwp_pointer_constraints_v1_interface.name) == 0)
        constraints = wl_registry_bind(registry, id, &zwp_pointer_constraints_v1_interface, 1);
    else if (strcmp(interface, zwp_relative_pointer_manager_v1_interface.name) == 0)
        relative_manager = wl_registry_bind(registry, id, &zwp_relative_pointer_manager_v1_interface, 1);
    else if (strcmp(interface, ext_workspace_manager_v1_interface.name) == 0)
        workspace_manager = wl_registry_bind(registry, id, &ext_workspace_manager_v1_interface, 1);
    else if (strcmp(interface, ext_session_lock_manager_v1_interface.name) == 0)
        lock_manager = wl_registry_bind(registry, id, &ext_session_lock_manager_v1_interface, 1);
    else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0)
        layer_shell = wl_registry_bind(registry, id, &zwlr_layer_shell_v1_interface, 4);
}

static void registry_remove(void *data, struct wl_registry *registry, uint32_t id)
{
}

static const struct wl_registry_listener registry_listener = {.global = registry_global,
                                                              .global_remove = registry_remove};

/* The window */

static struct wl_surface *surface;
static struct xdg_surface *xdg_surface;
static struct xdg_toplevel *toplevel;
static int width = 400, height = 300, pending_w, pending_h;
static bool activated, pending_activated, maximized, fullscreen, pending_maximized, pending_fullscreen;
static bool move_on_press; /* "move": a left press asks to be moved, like a title bar. */
static uint32_t color = 0xff336699;

static struct wl_buffer *buffer_make(int w, int h)
{
    int stride = w * 4, size = stride * h;
    int fd = memfd_create("probe", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, size) < 0)
        return NULL;
    uint32_t *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) {
        close(fd);
        return NULL;
    }
    for (int i = 0; i < w * h; ++i)
        pixels[i] = activated ? color : 0xff444444;
    munmap(pixels, size);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    return buffer;
}

static void buffer_release(void *data, struct wl_buffer *buffer)
{
    wl_buffer_destroy(buffer);
}

static const struct wl_buffer_listener buffer_listener = {.release = buffer_release};

static void xdg_surface_configure(void *data, struct xdg_surface *s, uint32_t serial)
{
    if (pending_w > 0)
        width = pending_w;
    if (pending_h > 0)
        height = pending_h;
    activated = pending_activated, maximized = pending_maximized, fullscreen = pending_fullscreen;
    say("configure %d %d %s%s%s", width, height, activated ? "activated" : "inactive",
        maximized ? " maximized" : "", fullscreen ? " fullscreen" : "");
    xdg_surface_ack_configure(s, serial);
    struct wl_buffer *buffer = buffer_make(width, height);
    if (!buffer)
        return;
    wl_buffer_add_listener(buffer, &buffer_listener, NULL);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, width, height);
    wl_surface_commit(surface);
}

static const struct xdg_surface_listener xdg_surface_listener = {.configure = xdg_surface_configure};

static void toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
    pending_w = w, pending_h = h;
    pending_activated = pending_maximized = pending_fullscreen = false;
    uint32_t *state;
    wl_array_for_each(state, states) {
        if (*state == XDG_TOPLEVEL_STATE_ACTIVATED)
            pending_activated = true;
        else if (*state == XDG_TOPLEVEL_STATE_MAXIMIZED)
            pending_maximized = true;
        else if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN)
            pending_fullscreen = true;
    }
}

static void toplevel_close(void *data, struct xdg_toplevel *t)
{
    say("close");
    running = false;
}

static const struct xdg_toplevel_listener toplevel_listener = {.configure = toplevel_configure,
                                                               .close = toplevel_close};

/* "keymap NAME": the first layout's name, as xkb has it ("English (US)"). */
static void keyboard_keymap(void *data, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size)
{
    char *text = size ? mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    close(fd);
    if (text == MAP_FAILED)
        return;
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *map = context ? xkb_keymap_new_from_buffer(context, text, strnlen(text, size),
                                                                   XKB_KEYMAP_FORMAT_TEXT_V1,
                                                                   XKB_KEYMAP_COMPILE_NO_FLAGS)
                                     : NULL;
    munmap(text, size);
    if (map) {
        const char *name = xkb_keymap_layout_get_name(map, 0);
        say("keymap %s", name ? name : "?");
        xkb_keymap_unref(map);
    }
    if (context)
        xkb_context_unref(context);
}

static void keyboard_enter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s,
                           struct wl_array *keys)
{
    say("focus");
}

static void keyboard_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s)
{
    say("unfocus");
}

static void keyboard_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key,
                         uint32_t state)
{
    say("key %u %s", key, state ? "pressed" : "released");
    if (session_lock && key == KEY_ESC && state) {
        ext_session_lock_v1_unlock_and_destroy(session_lock);
        session_lock = NULL;
        say("unlocked");
        running = false;
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t depressed,
                               uint32_t latched, uint32_t locked, uint32_t group)
{
}

static void keyboard_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay)
{
    say("repeat %d %d", rate, delay);
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap, .enter = keyboard_enter, .leave = keyboard_leave,
    .key = keyboard_key,       .modifiers = keyboard_modifiers, .repeat_info = keyboard_repeat};

static void pointer_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x,
                          wl_fixed_t y)
{
    last_serial = serial;
    say("pointer %d %d", wl_fixed_to_int(x), wl_fixed_to_int(y));
}

static void pointer_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s)
{
    if (lock_pointer)
        say("leave");
}

static void pointer_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
}

static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t state)
{
    last_serial = serial;
    say("button %u %s", button, state ? "pressed" : "released");
    if (move_on_press && button == BTN_LEFT && state)
        xdg_toplevel_move(toplevel, seat, serial);
}

static void pointer_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value)
{
}

static const struct wl_pointer_listener pointer_listener = {.enter = pointer_enter,
                                                            .leave = pointer_leave,
                                                            .motion = pointer_motion,
                                                            .button = pointer_button,
                                                            .axis = pointer_axis};

/* probe window ... lock */

static void locked_locked(void *data, struct zwp_locked_pointer_v1 *l)
{
    say("locked");
}

static void locked_unlocked(void *data, struct zwp_locked_pointer_v1 *l)
{
    say("unlocked");
}

static const struct zwp_locked_pointer_v1_listener locked_listener = {.locked = locked_locked,
                                                                      .unlocked = locked_unlocked};

static void relative_motion(void *data, struct zwp_relative_pointer_v1 *r, uint32_t hi, uint32_t lo, wl_fixed_t dx,
                            wl_fixed_t dy, wl_fixed_t udx, wl_fixed_t udy)
{
    say("relative %d %d", wl_fixed_to_int(dx), wl_fixed_to_int(dy));
}

static const struct zwp_relative_pointer_v1_listener relative_listener = {.relative_motion = relative_motion};

static void lock_to(struct wl_pointer *pointer)
{
    if (!constraints || !relative_manager) {
        fprintf(stderr, "probe: no pointer constraints or relative pointer\n");
        return;
    }
    struct zwp_locked_pointer_v1 *locked = zwp_pointer_constraints_v1_lock_pointer(
        constraints, surface, pointer, NULL, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    zwp_locked_pointer_v1_add_listener(locked, &locked_listener, NULL);
    struct zwp_relative_pointer_v1 *relative = zwp_relative_pointer_manager_v1_get_relative_pointer(relative_manager, pointer);
    zwp_relative_pointer_v1_add_listener(relative, &relative_listener, NULL);
}

/* A keyboard and a pointer once the seat has them (headless starts with
   neither, until a virtual one comes). */
static void seat_capabilities(void *data, struct wl_seat *s, uint32_t caps)
{
    static struct wl_keyboard *keyboard;
    static struct wl_pointer *pointer;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
        keyboard = wl_seat_get_keyboard(s);
        wl_keyboard_add_listener(keyboard, &keyboard_listener, NULL);
    }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
        pointer = wl_seat_get_pointer(s);
        wl_pointer_add_listener(pointer, &pointer_listener, NULL);
        if (lock_pointer && surface)
            lock_to(pointer);
    }
}

static void seat_name(void *data, struct wl_seat *s, const char *seat_name)
{
}

static const struct wl_seat_listener seat_listener = {.capabilities = seat_capabilities, .name = seat_name};

static void decoration_configure(void *data, struct zxdg_toplevel_decoration_v1 *decoration, uint32_t mode)
{
    say("decoration %s", mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE ? "server" : "client");
}

static const struct zxdg_toplevel_decoration_v1_listener decoration_listener = {.configure = decoration_configure};

/* activate: SIGUSR1 has the window ask for focus. */
static int activate_on; /* 1 with no input's serial, 2 with the last one. */
static int signal_pipe[2] = {-1, -1};

static void on_usr1(int signal)
{
    if (write(signal_pipe[1], "a", 1) < 0) {
    }
}

static void token_done(void *data, struct xdg_activation_token_v1 *token, const char *text)
{
    xdg_activation_v1_activate(activation, text, surface);
    xdg_activation_token_v1_destroy(token);
    say("activation asked");
}

static const struct xdg_activation_token_v1_listener token_listener = {.done = token_done};

static void request_activation(void)
{
    if (!activation)
        return;
    struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(activation);
    xdg_activation_token_v1_add_listener(token, &token_listener, NULL);
    if (activate_on == 2)
        xdg_activation_token_v1_set_serial(token, last_serial, seat);
    xdg_activation_token_v1_set_surface(token, surface);
    xdg_activation_token_v1_commit(token);
}

static int window(int argc, char **argv, struct wl_display *display)
{
    /* Numbers: the size, then the minimum; words: what it does. */
    int numbers[4] = {0}, count = 0, min_w = 0, min_h = 0;
    bool server_side = false, client_side = false;
    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "move") == 0)
            move_on_press = true;
        else if (strcmp(argv[i], "deco") == 0)
            server_side = true;
        else if (strcmp(argv[i], "csd") == 0)
            client_side = true;
        else if (strcmp(argv[i], "lock") == 0)
            lock_pointer = true;
        else if (strcmp(argv[i], "activate") == 0)
            activate_on = 1;
        else if (strcmp(argv[i], "activate=serial") == 0)
            activate_on = 2;
        else if (count < 4)
            numbers[count++] = atoi(argv[i]);
    }
    if (count >= 2)
        width = numbers[0], height = numbers[1];
    if (count >= 4)
        min_w = numbers[2], min_h = numbers[3];
    if (output)
        wl_output_add_listener(output, &output_listener, NULL);
    surface = wl_compositor_create_surface(compositor);
    wl_seat_add_listener(seat, &seat_listener, NULL);
    xdg_surface = xdg_wm_base_get_xdg_surface(wm_base, surface);
    xdg_surface_add_listener(xdg_surface, &xdg_surface_listener, NULL);
    toplevel = xdg_surface_get_toplevel(xdg_surface);
    xdg_toplevel_add_listener(toplevel, &toplevel_listener, NULL);
    xdg_toplevel_set_app_id(toplevel, name);
    xdg_toplevel_set_title(toplevel, name);
    if (min_w || min_h)
        xdg_toplevel_set_min_size(toplevel, min_w, min_h);
    if ((server_side || client_side) && decoration_manager) {
        struct zxdg_toplevel_decoration_v1 *decoration =
            zxdg_decoration_manager_v1_get_toplevel_decoration(decoration_manager, toplevel);
        zxdg_toplevel_decoration_v1_add_listener(decoration, &decoration_listener, NULL);
        zxdg_toplevel_decoration_v1_set_mode(decoration, server_side ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                                                                     : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
    }
    wl_surface_commit(surface);
    if (!activate_on) {
        while (running && wl_display_dispatch(display) != -1)
            ;
        say("gone");
        return 0;
    }
    /* SIGUSR1 through a pipe, so the loop wakes for it. */
    if (pipe(signal_pipe) < 0)
        return 1;
    struct sigaction action = {.sa_handler = on_usr1};
    sigaction(SIGUSR1, &action, NULL);
    while (running) {
        while (wl_display_prepare_read(display) != 0)
            wl_display_dispatch_pending(display);
        wl_display_flush(display);
        struct pollfd fds[2] = {{wl_display_get_fd(display), POLLIN, 0}, {signal_pipe[0], POLLIN, 0}};
        if (poll(fds, 2, -1) < 0) {
            wl_display_cancel_read(display);
            continue;
        }
        if (fds[0].revents & POLLIN) {
            if (wl_display_read_events(display) < 0)
                break;
        } else {
            wl_display_cancel_read(display);
        }
        if (fds[0].revents & (POLLERR | POLLHUP))
            break;
        if (wl_display_dispatch_pending(display) < 0)
            break;
        if (fds[1].revents & POLLIN) {
            char byte;
            if (read(signal_pipe[0], &byte, 1) == 1)
                request_activation();
        }
    }
    say("gone");
    return 0;
}

/* A layer surface */

static bool want_popup;
static struct zwlr_layer_surface_v1 *the_layer;
static struct wl_surface *popup_surface;

static void popup_xdg_configure(void *data, struct xdg_surface *xdg, uint32_t serial)
{
    xdg_surface_ack_configure(xdg, serial);
    struct wl_buffer *buffer = buffer_make(60, 40);
    if (!buffer)
        return;
    wl_buffer_add_listener(buffer, &buffer_listener, NULL);
    wl_surface_attach(popup_surface, buffer, 0, 0);
    wl_surface_damage(popup_surface, 0, 0, 60, 40);
    wl_surface_commit(popup_surface);
}

static const struct xdg_surface_listener popup_xdg_listener = {.configure = popup_xdg_configure};

static void popup_configure(void *data, struct xdg_popup *popup, int32_t x, int32_t y, int32_t w, int32_t h)
{
    say("popup configure %d %d", w, h);
}

static void popup_done(void *data, struct xdg_popup *popup)
{
    say("popup done");
}

static void popup_repositioned(void *data, struct xdg_popup *popup, uint32_t token) {}

static const struct xdg_popup_listener popup_listener = {
    .configure = popup_configure, .popup_done = popup_done, .repositioned = popup_repositioned};

/* As callia makes its menus: xdg_surface.get_popup without a parent, then
   the layer surface's get_popup, then the first commit. */
static void layer_popup(void)
{
    popup_surface = wl_compositor_create_surface(compositor);
    struct xdg_surface *xdg = xdg_wm_base_get_xdg_surface(wm_base, popup_surface);
    xdg_surface_add_listener(xdg, &popup_xdg_listener, NULL);
    struct xdg_positioner *positioner = xdg_wm_base_create_positioner(wm_base);
    xdg_positioner_set_size(positioner, 60, 40);
    xdg_positioner_set_anchor_rect(positioner, 0, 0, 10, 10);
    struct xdg_popup *popup = xdg_surface_get_popup(xdg, NULL, positioner);
    xdg_popup_add_listener(popup, &popup_listener, NULL);
    zwlr_layer_surface_v1_get_popup(the_layer, popup);
    xdg_positioner_destroy(positioner);
    wl_surface_commit(popup_surface);
}

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *layer, uint32_t serial, uint32_t w, uint32_t h)
{
    if (w)
        width = (int)w;
    if (h)
        height = (int)h;
    say("configure %d %d", width, height);
    zwlr_layer_surface_v1_ack_configure(layer, serial);
    struct wl_buffer *buffer = buffer_make(width, height);
    if (!buffer)
        return;
    wl_buffer_add_listener(buffer, &buffer_listener, NULL);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, width, height);
    wl_surface_commit(surface);
    if (want_popup) {
        want_popup = false;
        layer_popup();
    }
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *layer)
{
    say("close");
    running = false;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {.configure = layer_configure,
                                                                    .closed = layer_closed};

/* probe layer NAME LAYER ANCHOR SIZE EXCLUSIVE [KEYBOARD] */
static int layer(int argc, char **argv, struct wl_display *display)
{
    static const char *const layers[] = {"background", "bottom", "top", "overlay"};
    static const char *const keyboards[] = {"none", "exclusive", "on_demand"};
    uint32_t level = 2, keyboard = 0, anchor = 0;
    int size = atoi(argv[5]), exclusive = atoi(argv[6]);
    for (uint32_t i = 0; i < 4; ++i)
        if (strcmp(argv[3], layers[i]) == 0)
            level = i;
    for (uint32_t i = 0; argc > 7 && i < 3; ++i)
        if (strcmp(argv[7], keyboards[i]) == 0)
            keyboard = i;
    const uint32_t left = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT, right = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
                   top = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, bottom = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
    int w = 0, h = 0;
    if (strcmp(argv[4], "bottom") == 0)
        anchor = bottom | left | right, h = size;
    else if (strcmp(argv[4], "top") == 0)
        anchor = top | left | right, h = size;
    else if (strcmp(argv[4], "left") == 0)
        anchor = left | top | bottom, w = size;
    else if (strcmp(argv[4], "right") == 0)
        anchor = right | top | bottom, w = size;
    else
        w = h = size; /* Centred. */
    width = w ? w : width, height = h ? h : height;
    wl_seat_add_listener(seat, &seat_listener, NULL);
    surface = wl_compositor_create_surface(compositor);
    struct zwlr_layer_surface_v1 *layer_surface =
        zwlr_layer_shell_v1_get_layer_surface(layer_shell, surface, NULL, level, name);
    the_layer = layer_surface;
    want_popup = argc > 8 && strcmp(argv[8], "popup") == 0;
    zwlr_layer_surface_v1_add_listener(layer_surface, &layer_listener, NULL);
    zwlr_layer_surface_v1_set_anchor(layer_surface, anchor);
    zwlr_layer_surface_v1_set_size(layer_surface, (uint32_t)w, (uint32_t)h);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_surface, exclusive);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_surface, keyboard);
    wl_surface_commit(surface);
    while (running && wl_display_dispatch(display) != -1)
        ;
    say("gone");
    return 0;
}

/* probe mode [floating|tiling]: livia's mode, printed as it changes; with a
   mode, asked for first. */

static void mode_event(void *data, struct livia_mode_manager_v1 *m, uint32_t mode)
{
    say("%s", mode == LIVIA_MODE_MANAGER_V1_MODE_TILING ? "tiling" : "floating");
}

static void mode_urgent_ignored(void *data, struct livia_mode_manager_v1 *m,
                                struct zwlr_foreign_toplevel_handle_v1 *h, uint32_t urgent)
{
}

static const struct livia_mode_manager_v1_listener mode_listener = {.mode = mode_event,
                                                                     .urgent = mode_urgent_ignored};

static int mode(int argc, char **argv, struct wl_display *display)
{
    livia_mode_manager_v1_add_listener(mode_manager, &mode_listener, NULL);
    if (argc > 2)
        livia_mode_manager_v1_set_mode(mode_manager, strcmp(argv[2], "tiling") == 0
                                                         ? LIVIA_MODE_MANAGER_V1_MODE_TILING
                                                         : LIVIA_MODE_MANAGER_V1_MODE_FLOATING);
    while (running && wl_display_dispatch(display) != -1)
        ;
    return 0;
}

/* probe toplevels: the window list */

struct handle {
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char title[128];
    char state[64];
    char said[200];
    bool announced;
    int workspace; /* livia-mode-v1's place; -1 until said. */
};

static struct handle handles[32];
static int handle_count;

static struct handle *handle_of(struct zwlr_foreign_toplevel_handle_v1 *h)
{
    for (int i = 0; i < handle_count; ++i)
        if (handles[i].handle == h)
            return &handles[i];
    return NULL;
}

static void handle_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *title)
{
    struct handle *handle = handle_of(h);
    if (handle)
        snprintf(handle->title, sizeof handle->title, "%s", title);
}

static void handle_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *app_id)
{
}

static void handle_output_enter(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o)
{
}

static void handle_output_leave(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o)
{
}

static void handle_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *states)
{
    struct handle *handle = handle_of(h);
    if (!handle)
        return;
    static const char *const names[] = {"maximized", "minimized", "activated", "fullscreen"};
    static const int order[] = {2, 1, 0, 3}; /* activated, minimized, maximized, fullscreen */
    bool on[4] = {false};
    uint32_t *state;
    wl_array_for_each(state, states) {
        if (*state < 4)
            on[*state] = true;
    }
    handle->state[0] = 0;
    for (int i = 0; i < 4; ++i) {
        if (on[order[i]]) {
            strcat(handle->state, " ");
            strcat(handle->state, names[order[i]]);
        }
    }
}

static void workspaces_say(void);
static bool following_workspaces;

static void handle_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h)
{
    if (following_workspaces) {
        if (handle_of(h))
            handle_of(h)->announced = true;
        workspaces_say();
        return;
    }
    struct handle *handle = handle_of(h);
    if (!handle)
        return;
    if (!handle->announced) {
        handle->announced = true;
        say("toplevel %s", handle->title);
    }
    char line[200];
    snprintf(line, sizeof line, "state %s%s", handle->title, handle->state);
    if (strcmp(line, handle->said) != 0) {
        snprintf(handle->said, sizeof handle->said, "%s", line);
        say("%s", line);
    }
}

static void handle_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h)
{
    struct handle *handle = handle_of(h);
    if (handle) {
        if (!following_workspaces)
            say("closed %s", handle->title);
        handle->handle = NULL;
    }
    zwlr_foreign_toplevel_handle_v1_destroy(h);
    if (following_workspaces)
        workspaces_say();
}

static void handle_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
                          struct zwlr_foreign_toplevel_handle_v1 *parent)
{
}

static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = {
    .title = handle_title,
    .app_id = handle_app_id,
    .output_enter = handle_output_enter,
    .output_leave = handle_output_leave,
    .state = handle_state,
    .done = handle_done,
    .closed = handle_closed,
    .parent = handle_parent,
};

static void manager_toplevel(void *data, struct zwlr_foreign_toplevel_manager_v1 *m,
                             struct zwlr_foreign_toplevel_handle_v1 *h)
{
    if (handle_count == (int)(sizeof handles / sizeof *handles)) {
        zwlr_foreign_toplevel_handle_v1_destroy(h);
        return;
    }
    handles[handle_count++] = (struct handle){.handle = h, .workspace = -1};
    zwlr_foreign_toplevel_handle_v1_add_listener(h, &handle_listener, NULL);
}

static void manager_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *m)
{
}

static const struct zwlr_foreign_toplevel_manager_v1_listener toplevel_manager_listener = {
    .toplevel = manager_toplevel, .finished = manager_finished};

static void toplevels_urgent(void *data, struct livia_mode_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h,
                             uint32_t urgent)
{
    struct handle *handle = handle_of(h);
    if (handle && !following_workspaces)
        say("urgent %s %u", handle->title, urgent);
}

static void toplevels_mode(void *data, struct livia_mode_manager_v1 *m, uint32_t value)
{
}

static void toplevels_identifier(void *data, struct livia_mode_manager_v1 *m,
                                 struct zwlr_foreign_toplevel_handle_v1 *h, const char *identifier)
{
}

static void toplevels_place(void *data, struct livia_mode_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h,
                            uint32_t workspace, uint32_t floating)
{
    struct handle *handle = handle_of(h);
    if (!handle)
        return;
    handle->workspace = (int)workspace;
    if (following_workspaces)
        workspaces_say();
    else
        say("place %s %u %s", handle->title, workspace + 1, floating ? "floating" : "tiled");
}

static const struct livia_mode_manager_v1_listener toplevels_mode_listener = {
    .mode = toplevels_mode, .urgent = toplevels_urgent, .identifier = toplevels_identifier, .place = toplevels_place};

static int toplevels(int argc, char **argv, struct wl_display *display)
{
    zwlr_foreign_toplevel_manager_v1_add_listener(toplevel_manager, &toplevel_manager_listener, NULL);
    if (mode_manager)
        livia_mode_manager_v1_add_listener(mode_manager, &toplevels_mode_listener, NULL);
    wl_display_roundtrip(display);
    wl_display_roundtrip(display);
    if (argc > 3) {
        for (int i = 0; i < handle_count; ++i) {
            struct zwlr_foreign_toplevel_handle_v1 *h = handles[i].handle;
            if (!h || strcmp(handles[i].title, argv[3]) != 0)
                continue;
            if (strcmp(argv[2], "activate") == 0)
                zwlr_foreign_toplevel_handle_v1_activate(h, seat);
            else if (strcmp(argv[2], "minimize") == 0)
                zwlr_foreign_toplevel_handle_v1_set_minimized(h);
            else if (strcmp(argv[2], "restore") == 0)
                zwlr_foreign_toplevel_handle_v1_unset_minimized(h);
            else if (strcmp(argv[2], "close") == 0)
                zwlr_foreign_toplevel_handle_v1_close(h);
            else if (strcmp(argv[2], "workspace") == 0 && argc > 4 && mode_manager)
                livia_mode_manager_v1_set_workspace(mode_manager, h, (uint32_t)(atoi(argv[4]) - 1));
        }
        wl_display_roundtrip(display);
        return 0;
    }
    while (running && wl_display_dispatch(display) != -1)
        ;
    return 0;
}

/* probe workspaces: what callia's workspaces show, from ext-workspace-v1
   (shown, by coordinate) and the window list with livia-mode-v1's places
   (occupied, and the focused window's title). */

struct probe_workspace {
    struct ext_workspace_handle_v1 *handle;
    int index; /* Its coordinate; -1 until said. */
    bool active;
};

static struct probe_workspace probe_workspaces[16];
static int probe_workspace_count;
static bool workspaces_ready;

static void workspaces_say(void)
{
    if (!workspaces_ready)
        return;
    char active[17] = "", occupied[17] = "";
    const char *title = "-";
    int a = 0, o = 0;
    for (int index = 0; index < 9; ++index) {
        for (int i = 0; i < probe_workspace_count; ++i) {
            if (probe_workspaces[i].handle && probe_workspaces[i].index == index && probe_workspaces[i].active)
                active[a++] = (char)('1' + index);
        }
        for (int i = 0; i < handle_count; ++i) {
            if (handles[i].handle && handles[i].announced && handles[i].workspace == index) {
                occupied[o++] = (char)('1' + index);
                break;
            }
        }
    }
    for (int i = 0; i < handle_count; ++i) {
        if (handles[i].handle && strstr(handles[i].state, " activated"))
            title = handles[i].title;
    }
    static char last[200];
    char line[200];
    snprintf(line, sizeof line, "A=%s O=%s %s", active, occupied, title);
    if (strcmp(line, last) != 0) {
        snprintf(last, sizeof last, "%s", line);
        say("%s", line);
    }
}

static void ws_id(void *data, struct ext_workspace_handle_v1 *h, const char *id) {}
static void ws_name(void *data, struct ext_workspace_handle_v1 *h, const char *n) {}
static void ws_coordinates(void *data, struct ext_workspace_handle_v1 *h, struct wl_array *coordinates)
{
    struct probe_workspace *workspace = data;
    if (coordinates->size >= sizeof(uint32_t))
        workspace->index = (int)*(uint32_t *)coordinates->data;
}
static void ws_state(void *data, struct ext_workspace_handle_v1 *h, uint32_t state)
{
    ((struct probe_workspace *)data)->active = state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE;
}
static void ws_capabilities(void *data, struct ext_workspace_handle_v1 *h, uint32_t capabilities) {}
static void ws_removed(void *data, struct ext_workspace_handle_v1 *h)
{
    ((struct probe_workspace *)data)->handle = NULL;
    ext_workspace_handle_v1_destroy(h);
}

static const struct ext_workspace_handle_v1_listener ws_listener = {
    .id = ws_id, .name = ws_name, .coordinates = ws_coordinates, .state = ws_state,
    .capabilities = ws_capabilities, .removed = ws_removed};

static void wm_group(void *data, struct ext_workspace_manager_v1 *m, struct ext_workspace_group_handle_v1 *g) {}
static void wm_workspace(void *data, struct ext_workspace_manager_v1 *m, struct ext_workspace_handle_v1 *h)
{
    if (probe_workspace_count == (int)(sizeof probe_workspaces / sizeof *probe_workspaces)) {
        ext_workspace_handle_v1_destroy(h);
        return;
    }
    struct probe_workspace *workspace = &probe_workspaces[probe_workspace_count++];
    *workspace = (struct probe_workspace){.handle = h, .index = -1};
    ext_workspace_handle_v1_add_listener(h, &ws_listener, workspace);
}
static void wm_done(void *data, struct ext_workspace_manager_v1 *m)
{
    workspaces_ready = true;
    workspaces_say();
}
static void wm_finished(void *data, struct ext_workspace_manager_v1 *m) {}

static const struct ext_workspace_manager_v1_listener wm_listener = {
    .workspace_group = wm_group, .workspace = wm_workspace, .done = wm_done, .finished = wm_finished};

static int workspaces(struct wl_display *display)
{
    following_workspaces = true;
    zwlr_foreign_toplevel_manager_v1_add_listener(toplevel_manager, &toplevel_manager_listener, NULL);
    livia_mode_manager_v1_add_listener(mode_manager, &toplevels_mode_listener, NULL);
    ext_workspace_manager_v1_add_listener(workspace_manager, &wm_listener, NULL);
    while (running && wl_display_dispatch(display) != -1)
        ;
    return 0;
}

/* probe lock: the session locked, a surface on the first output */

static void lock_surface_configure(void *data, struct ext_session_lock_surface_v1 *lock_surface, uint32_t serial,
                                   uint32_t w, uint32_t h)
{
    width = (int)w, height = (int)h;
    say("configure %d %d", width, height);
    ext_session_lock_surface_v1_ack_configure(lock_surface, serial);
    struct wl_buffer *buffer = buffer_make(width, height);
    if (!buffer)
        return;
    wl_buffer_add_listener(buffer, &buffer_listener, NULL);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, width, height);
    wl_surface_commit(surface);
}

static const struct ext_session_lock_surface_v1_listener lock_surface_listener = {.configure =
                                                                                     lock_surface_configure};

static void lock_locked(void *data, struct ext_session_lock_v1 *lock)
{
    say("locked");
}

static void lock_finished(void *data, struct ext_session_lock_v1 *lock)
{
    say("finished");
    running = false;
}

static const struct ext_session_lock_v1_listener lock_listener = {.locked = lock_locked,
                                                                  .finished = lock_finished};

static int lock(struct wl_display *display)
{
    wl_seat_add_listener(seat, &seat_listener, NULL);
    session_lock = ext_session_lock_manager_v1_lock(lock_manager);
    ext_session_lock_v1_add_listener(session_lock, &lock_listener, NULL);
    surface = wl_compositor_create_surface(compositor);
    struct ext_session_lock_surface_v1 *lock_surface =
        ext_session_lock_v1_get_lock_surface(session_lock, surface, output);
    ext_session_lock_surface_v1_add_listener(lock_surface, &lock_surface_listener, NULL);
    while (running && wl_display_dispatch(display) != -1)
        ;
    wl_display_roundtrip(display);
    say("gone");
    return 0;
}

/* Input */

static uint32_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

static struct xkb_keymap *keymap;

/* The evdev code of the key whose unshifted sym is sym, or -1. */
static int key_code(xkb_keysym_t sym)
{
    for (xkb_keycode_t code = xkb_keymap_min_keycode(keymap); code <= xkb_keymap_max_keycode(keymap); ++code) {
        const xkb_keysym_t *syms;
        if (xkb_keymap_key_get_syms_by_level(keymap, code, 0, 0, &syms) > 0 && syms[0] == sym)
            return (int)code - 8;
    }
    return -1;
}

static int key_named(const char *text)
{
    static const struct {
        const char *name, *sym;
    } mods[] = {{"super", "Super_L"}, {"alt", "Alt_L"}, {"ctrl", "Control_L"}, {"shift", "Shift_L"}};
    for (size_t i = 0; i < sizeof mods / sizeof *mods; ++i) {
        if (strcasecmp(text, mods[i].name) == 0)
            text = mods[i].sym;
    }
    xkb_keysym_t sym = xkb_keysym_from_name(text, XKB_KEYSYM_CASE_INSENSITIVE);
    return sym == XKB_KEY_NoSymbol ? -1 : key_code(sym);
}

static void send_modifiers(struct zwp_virtual_keyboard_v1 *keyboard, struct xkb_state *state, uint32_t code,
                           enum xkb_key_direction direction)
{
    if (!xkb_state_update_key(state, code + 8, direction))
        return;
    zwp_virtual_keyboard_v1_modifiers(keyboard, xkb_state_serialize_mods(state, XKB_STATE_MODS_DEPRESSED),
                                      xkb_state_serialize_mods(state, XKB_STATE_MODS_LATCHED),
                                      xkb_state_serialize_mods(state, XKB_STATE_MODS_LOCKED),
                                      xkb_state_serialize_layout(state, XKB_STATE_LAYOUT_EFFECTIVE));
}

static int input(int argc, char **argv, struct wl_display *display)
{
    if (!seat || !output || !keyboard_manager || !pointer_manager) {
        fprintf(stderr, "probe: input needs a seat, an output and both virtual input managers\n");
        return 1;
    }
    wl_output_add_listener(output, &output_listener, NULL);
    wl_display_roundtrip(display);
    uint32_t extent_w = (uint32_t)output_w, extent_h = (uint32_t)output_h;
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    keymap = xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
    struct xkb_state *state = xkb_state_new(keymap);
    char *text = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t size = strlen(text) + 1;
    int fd = memfd_create("keymap", MFD_CLOEXEC);
    if (fd < 0 || write(fd, text, size) != (ssize_t)size)
        return 1;
    free(text);
    struct zwp_virtual_keyboard_v1 *keyboard = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(keyboard_manager, seat);
    zwp_virtual_keyboard_v1_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)size);
    close(fd);
    struct zwlr_virtual_pointer_v1 *pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(pointer_manager, seat);
    wl_display_roundtrip(display);

    char line[256];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        char command[32] = "", argument[200] = "";
        int x, y;
        if (sscanf(line, "%31s %199s", command, argument) < 1)
            continue;
        if (strcmp(command, "rel") == 0 && sscanf(line, "rel %d %d", &x, &y) == 2) {
            zwlr_virtual_pointer_v1_motion(pointer, now_ms(), wl_fixed_from_int(x), wl_fixed_from_int(y));
            zwlr_virtual_pointer_v1_frame(pointer);
        } else if (strcmp(command, "wheel") == 0 && sscanf(line, "wheel %d", &y) == 1) {
            /* Notches down (negative: up), as a mouse wheel sends them. */
            zwlr_virtual_pointer_v1_axis_source(pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
            zwlr_virtual_pointer_v1_axis_discrete(pointer, now_ms(), WL_POINTER_AXIS_VERTICAL_SCROLL,
                                                  wl_fixed_from_int(15 * y), y);
            zwlr_virtual_pointer_v1_frame(pointer);
        } else if (strcmp(command, "move") == 0 && sscanf(line, "move %d %d", &x, &y) == 2) {
            zwlr_virtual_pointer_v1_motion_absolute(pointer, now_ms(), (uint32_t)x, (uint32_t)y, extent_w, extent_h);
            zwlr_virtual_pointer_v1_frame(pointer);
        } else if (strcmp(command, "press") == 0 || strcmp(command, "release") == 0 ||
                   strcmp(command, "click") == 0) {
            uint32_t button = strcmp(argument, "right") == 0 ? BTN_RIGHT : BTN_LEFT;
            if (strcmp(command, "release") != 0) {
                zwlr_virtual_pointer_v1_button(pointer, now_ms(), button, WL_POINTER_BUTTON_STATE_PRESSED);
                zwlr_virtual_pointer_v1_frame(pointer);
            }
            if (strcmp(command, "press") != 0) {
                zwlr_virtual_pointer_v1_button(pointer, now_ms(), button, WL_POINTER_BUTTON_STATE_RELEASED);
                zwlr_virtual_pointer_v1_frame(pointer);
            }
        } else if (strcmp(command, "key") == 0) {
            int codes[8], count = 0;
            for (char *save = NULL, *part = strtok_r(argument, "+", &save); part && count < 8;
                 part = strtok_r(NULL, "+", &save)) {
                if ((codes[count] = key_named(part)) < 0) {
                    fprintf(stderr, "probe: no key '%s'\n", part);
                    break;
                }
                ++count;
            }
            /* A virtual keyboard's keys don't move the compositor's modifiers:
               they're sent after each key, from this side's own state. */
            for (int i = 0; i < count; ++i) {
                zwp_virtual_keyboard_v1_key(keyboard, now_ms(), (uint32_t)codes[i], WL_KEYBOARD_KEY_STATE_PRESSED);
                send_modifiers(keyboard, state, (uint32_t)codes[i], XKB_KEY_DOWN);
            }
            for (int i = count - 1; i >= 0; --i) {
                zwp_virtual_keyboard_v1_key(keyboard, now_ms(), (uint32_t)codes[i], WL_KEYBOARD_KEY_STATE_RELEASED);
                send_modifiers(keyboard, state, (uint32_t)codes[i], XKB_KEY_UP);
            }
        } else if (strcmp(command, "down") == 0 || strcmp(command, "up") == 0) {
            /* One key held (down) or let go (up), for mod+drag. */
            int code = key_named(argument);
            bool down = strcmp(command, "down") == 0;
            if (code < 0) {
                fprintf(stderr, "probe: no key '%s'\n", argument);
                continue;
            }
            zwp_virtual_keyboard_v1_key(keyboard, now_ms(), (uint32_t)code,
                                        down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
            send_modifiers(keyboard, state, (uint32_t)code, down ? XKB_KEY_DOWN : XKB_KEY_UP);
        } else if (strcmp(command, "wait") == 0) {
            usleep((useconds_t)atoi(argument) * 1000);
        } else {
            fprintf(stderr, "probe: unknown command '%s'\n", line);
            continue;
        }
        wl_display_roundtrip(display);
        say("ok %s", line);
    }
    zwp_virtual_keyboard_v1_destroy(keyboard);
    zwlr_virtual_pointer_v1_destroy(pointer);
    wl_display_roundtrip(display);
    xkb_state_unref(state);
    xkb_keymap_unref(keymap);
    xkb_context_unref(context);
    return 0;
}

int main(int argc, char **argv)
{
    bool usage = argc < 2 || (strcmp(argv[1], "window") != 0 && strcmp(argv[1], "input") != 0 &&
                              strcmp(argv[1], "layer") != 0 && strcmp(argv[1], "globals") != 0 &&
                              strcmp(argv[1], "lock") != 0 && strcmp(argv[1], "workspaces") != 0 &&
                              strcmp(argv[1], "mode") != 0 && strcmp(argv[1], "toplevels") != 0) ||
                 (strcmp(argv[1], "window") == 0 && argc < 3) || (strcmp(argv[1], "layer") == 0 && argc < 7);
    if (usage) {
        fprintf(stderr, "Usage: probe window NAME [W H [MINW MINH]] [move] [deco|csd]\n"
                        "       probe layer NAME LAYER ANCHOR SIZE EXCLUSIVE [KEYBOARD [popup]]\n"
                        "       probe input\n"
                        "       probe globals\n"
                        "       probe lock\n"
                        "       probe workspaces\n"
                        "       probe mode [floating|tiling]\n"
                        "       probe toplevels [activate|minimize|restore|close TITLE | workspace TITLE N]\n");
        return 2;
    }
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) {
        fprintf(stderr, "probe: can't connect\n");
        return 1;
    }
    list_globals = strcmp(argv[1], "globals") == 0;
    if (strcmp(argv[1], "toplevels") == 0 || strcmp(argv[1], "workspaces") == 0)
        mode_version = 6;
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(display);
    int status = 0;
    if (list_globals) {
        fflush(stdout);
    } else if (strcmp(argv[1], "window") == 0) {
        name = argv[2];
        if (!compositor || !shm || !wm_base || !seat) {
            fprintf(stderr, "probe: missing a global\n");
            return 1;
        }
        status = window(argc, argv, display);
    } else if (strcmp(argv[1], "mode") == 0) {
        name = "mode";
        if (!mode_manager) {
            fprintf(stderr, "probe: missing a global\n");
            return 1;
        }
        status = mode(argc, argv, display);
    } else if (strcmp(argv[1], "toplevels") == 0) {
        name = "toplevels";
        if (!toplevel_manager || !seat) {
            fprintf(stderr, "probe: missing a global\n");
            return 1;
        }
        status = toplevels(argc, argv, display);
    } else if (strcmp(argv[1], "workspaces") == 0) {
        name = "ws";
        if (!workspace_manager || !toplevel_manager || !mode_manager) {
            fprintf(stderr, "probe: missing a global\n");
            return 1;
        }
        status = workspaces(display);
    } else if (strcmp(argv[1], "lock") == 0) {
        name = "lock";
        if (!compositor || !shm || !lock_manager || !seat || !output) {
            fprintf(stderr, "probe: missing a global\n");
            return 1;
        }
        status = lock(display);
    } else if (strcmp(argv[1], "layer") == 0) {
        name = argv[2];
        if (!compositor || !shm || !layer_shell || !seat || !wm_base) {
            fprintf(stderr, "probe: missing a global\n");
            return 1;
        }
        status = layer(argc, argv, display);
    } else {
        name = "input";
        status = input(argc, argv, display);
    }
    wl_display_disconnect(display);
    return status;
}
