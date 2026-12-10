/* livia: a floating-first Wayland compositor. Startup, outputs, spawning
   and shutdown; windows are in window.c, input in input.c, livia.conf in
   config.c. Built on wlroots like tinywl, with dwl.c as the reference. */
#define _GNU_SOURCE
#include "livia.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wlr/backend.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#ifndef VERSION
#define VERSION "0.7.0"
#endif

struct livia livia;

/* Spawning */

/* Run command through sh in a session of its own, detached from livia. */
pid_t spawn(const char *command)
{
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "livia: can't start %s: %s\n", command, strerror(errno));
        return -1;
    }
    if (pid > 0)
        return pid;
    setsid();
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    struct sigaction action = {.sa_handler = SIG_DFL};
    sigemptyset(&action.sa_mask);
    sigaction(SIGCHLD, &action, NULL);
    sigaction(SIGPIPE, &action, NULL);
    int null = open("/dev/null", O_RDONLY);
    if (null >= 0) {
        dup2(null, STDIN_FILENO);
        close(null);
    }
    execl("/bin/sh", "sh", "-c", command, (char *)NULL);
    _exit(127);
}

/* Brightness, as dwl does it: up or down by percent through logind's
   SetBrightness, so no root or udev rule is needed. Below 10% it moves a
   percent at a time, and it never goes dark. The level shows in callia's
   OSD through notify. */

static long backlight_read(const char *name, const char *file)
{
    char path[PATH_MAX];
    snprintf(path, sizeof path, "/sys/class/backlight/%s/%s", name, file);
    FILE *stream = fopen(path, "r");
    long value = -1;
    if (!stream)
        return -1;
    if (fscanf(stream, "%ld", &value) != 1)
        value = -1;
    fclose(stream);
    return value;
}

void brightness(int percent)
{
    DIR *directory = opendir("/sys/class/backlight");
    if (!directory)
        return;
    char name[NAME_MAX + 1] = "";
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        if (entry->d_name[0] != '.' && !strchr(entry->d_name, '\'')) {
            snprintf(name, sizeof name, "%s", entry->d_name);
            break;
        }
    }
    closedir(directory);
    long max, current;
    if (!name[0] || (max = backlight_read(name, "max_brightness")) <= 0 ||
        (current = backlight_read(name, "brightness")) < 0)
        return;
    bool low = percent > 0 ? current * 100 < max * 10 : current * 100 <= max * 10;
    long step = low ? max / 100 : max * labs(percent) / 100;
    if (step < 1)
        step = 1;
    long next = current + (percent > 0 ? step : -step), floor = max / 100 > 1 ? max / 100 : 1;
    next = next > max ? max : next < floor ? floor : next;
    char command[PATH_MAX + 256];
    snprintf(command, sizeof command,
             "busctl call org.freedesktop.login1 /org/freedesktop/login1/session/auto "
             "org.freedesktop.login1.Session SetBrightness ssu backlight '%s' %ld; notify osd brightness %ld",
             name, next, (next * 100 + max / 2) / max > 1 ? (next * 100 + max / 2) / max : 1);
    spawn(command);
}

/* Outputs */

/* The output at a point, or the nearest one; NULL with none. */
struct wlr_output *output_at(double lx, double ly)
{
    struct wlr_output *output = wlr_output_layout_output_at(livia.layout, lx, ly);
    if (output)
        return output;
    double x, y;
    wlr_output_layout_closest_point(livia.layout, NULL, lx, ly, &x, &y);
    return wlr_output_layout_output_at(livia.layout, x, y);
}

static void output_frame(struct wl_listener *listener, void *data)
{
    struct output *output = wl_container_of(listener, output, frame);
    overview_frame(output);
    blur_frame(output);
    if (!games_tearing(output->wlr_output)) {
        wlr_scene_output_commit(output->scene_output, NULL);
    } else if (wlr_scene_output_needs_frame(output->scene_output)) {
        /* A game asking to tear: shown as soon as it's drawn, when the
           output can. */
        struct wlr_output_state state;
        wlr_output_state_init(&state);
        if (wlr_scene_output_build_state(output->scene_output, &state, NULL)) {
            state.tearing_page_flip = true;
            if (!wlr_output_test_state(output->wlr_output, &state))
                state.tearing_page_flip = false;
            wlr_output_commit_state(output->wlr_output, &state);
        }
        wlr_output_state_finish(&state);
    }
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_scene_output_send_frame_done(output->scene_output, &now);
    mode_covers(); /* Windows moved, came or went: the dock's cover. */
}

/* Nested, the outer compositor resizing livia's window. */
static void output_request_state(struct wl_listener *listener, void *data)
{
    struct output *output = wl_container_of(listener, output, request_state);
    const struct wlr_output_event_request_state *event = data;
    wlr_output_commit_state(output->wlr_output, event->state);
}

static void output_destroy(struct wl_listener *listener, void *data)
{
    struct output *output = wl_container_of(listener, output, destroy);
    layers_close(output);
    blur_output_destroy(output);
    workspaces_output_gone(output->wlr_output);
    toplevels_output_gone(output->wlr_output);
    output->wlr_output->data = NULL;
    wl_list_remove(&output->frame.link);
    wl_list_remove(&output->request_state.link);
    wl_list_remove(&output->destroy.link);
    wl_list_remove(&output->link);
    free(output);
}

/* Into the layout at x, y, or after the others; the scene shows it there. */
void output_place(struct wlr_output *wlr_output, int x, int y, bool automatic)
{
    struct output *output = wlr_output->data;
    bool new = !wlr_output_layout_get(livia.layout, wlr_output);
    struct wlr_output_layout_output *layout_output = automatic
                                                         ? wlr_output_layout_add_auto(livia.layout, wlr_output)
                                                         : wlr_output_layout_add(livia.layout, wlr_output, x, y);
    if (new && layout_output && output && output->scene_output)
        wlr_scene_output_layout_add_output(livia.scene_layout, layout_output, output->scene_output);
}

/* The mode [monitor] asks for: its size, at its refresh or the highest. */
static struct wlr_output_mode *rule_mode(struct wlr_output *wlr_output, const struct monitor_rule *rule)
{
    struct wlr_output_mode *mode, *best = NULL;
    wl_list_for_each(mode, &wlr_output->modes, link) {
        if (mode->width != rule->width || mode->height != rule->height)
            continue;
        if (rule->refresh ? abs(mode->refresh - rule->refresh) < 500 : !best || mode->refresh > best->refresh)
            best = mode;
        if (rule->refresh && best)
            break;
    }
    return best;
}

/* [monitor]: on or off, the mode, scale and transform, committed only
   where they differ; then where it is in the layout. */
static void output_configure(struct output *output, bool added)
{
    struct wlr_output *wlr_output = output->wlr_output;
    const struct monitor_rule *rule = config_monitor(wlr_output->name);
    bool enabled = !rule || rule->enabled != false;
    /* Off for [idle] (screen_off_after): it stays off until input, whatever
       a save of livia.conf says meanwhile; its settings apply when it wakes. */
    if (output->idle_off && enabled && !added)
        return;
    struct wlr_output_state state;
    wlr_output_state_init(&state);
    if (added || enabled != wlr_output->enabled)
        wlr_output_state_set_enabled(&state, enabled);
    if (enabled) {
        struct wlr_output_mode *mode = rule && rule->width ? rule_mode(wlr_output, rule) : NULL;
        if (rule && rule->width && !mode && !wl_list_empty(&wlr_output->modes))
            fprintf(stderr, "livia: %s has no mode %dx%d%s; its preferred one instead\n", wlr_output->name,
                    rule->width, rule->height, rule->refresh ? " at that refresh" : "");
        if (rule && rule->width && !mode && wl_list_empty(&wlr_output->modes)) {
            /* Nested or headless: any size. */
            if (wlr_output->width != rule->width || wlr_output->height != rule->height || added)
                wlr_output_state_set_custom_mode(&state, rule->width, rule->height, rule->refresh);
        } else {
            if (!mode)
                mode = wlr_output_preferred_mode(wlr_output);
            if (mode && (mode != wlr_output->current_mode || added))
                wlr_output_state_set_mode(&state, mode);
        }
        float scale = rule && rule->scale ? rule->scale : 1;
        if (scale != wlr_output->scale)
            wlr_output_state_set_scale(&state, scale);
        enum wl_output_transform transform =
            rule && rule->transform != UNSET ? (enum wl_output_transform)rule->transform : WL_OUTPUT_TRANSFORM_NORMAL;
        if (transform != wlr_output->transform)
            wlr_output_state_set_transform(&state, transform);
    }
    if (state.committed && !wlr_output_commit_state(wlr_output, &state))
        fprintf(stderr, "livia: %s didn't take its [monitor] settings\n", wlr_output->name);
    wlr_output_state_finish(&state);
    if (!output->scene_output)
        return; /* Placed once its scene output exists. */
    if (!enabled) {
        if (wlr_output_layout_get(livia.layout, wlr_output)) {
            layers_close(output);
            wlr_output_layout_remove(livia.layout, wlr_output);
        }
        return;
    }
    struct wlr_box box;
    wlr_output_layout_get_box(livia.layout, wlr_output, &box);
    if (rule && rule->x != UNSET) {
        if (wlr_box_empty(&box) || box.x != rule->x || box.y != rule->y)
            output_place(wlr_output, rule->x, rule->y, false);
        output->positioned = true;
    } else if (wlr_box_empty(&box) || output->positioned) {
        output_place(wlr_output, 0, 0, true);
        output->positioned = false;
    }
}

/* livia.conf saved: every output as [monitor] says now. */
void outputs_configure(void)
{
    struct output *output;
    wl_list_for_each(output, &livia.outputs, link) output_configure(output, false);
}

static void new_output(struct wl_listener *listener, void *data)
{
    struct wlr_output *wlr_output = data;
    if (!wlr_output_init_render(wlr_output, livia.allocator, livia.renderer))
        return;
    struct output *output = calloc(1, sizeof *output);
    if (!output)
        return;
    output->wlr_output = wlr_output;
    wlr_output->data = output;
    wl_list_init(&output->layers);
    output_configure(output, true);
    output->frame.notify = output_frame;
    wl_signal_add(&wlr_output->events.frame, &output->frame);
    output->request_state.notify = output_request_state;
    wl_signal_add(&wlr_output->events.request_state, &output->request_state);
    output->destroy.notify = output_destroy;
    wl_signal_add(&wlr_output->events.destroy, &output->destroy);
    wl_list_insert(livia.outputs.prev, &output->link);

    output->scene_output = wlr_scene_output_create(livia.scene, wlr_output);
    output_configure(output, false); /* Into the layout, now that the scene can show it. */
    workspaces_output_new(wlr_output);
}

/* Outputs added, gone, moved or resized: everything placed again. */
static void layout_change(struct wl_listener *listener, void *data)
{
    struct output *output;
    wl_list_for_each(output, &livia.outputs, link) {
        wlr_output_layout_get_box(livia.layout, output->wlr_output, &output->usable);
        layers_arrange(output);
    }
    window_arrange_all();
    input_pointer_focus(0);
    protocols_outputs_changed();
    lock_arrange();
    workspaces_changed();
}

/* Signals */

static int handle_signal(int signal, void *data)
{
    wl_display_terminate(livia.display);
    return 0;
}

static int handle_child(int signal, void *data)
{
    /* Reap every child; -s's command ending doesn't end livia. */
    pid_t pid;
    int status;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        if (pid != livia.startup)
            continue;
        livia.startup = 0;
        /* The greeter's command is the session: livia ends with it, and
           exits as it did, for login's wrapper to count failures. */
        if (livia.greeter) {
            livia.greeter_status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            wl_display_terminate(livia.display);
        }
    }
    return 0;
}

static void find_nested(struct wlr_backend *backend, void *data)
{
    if (!wlr_backend_is_headless(backend))
        *(bool *)data = true;
}

static void usage(FILE *stream)
{
    fprintf(stream, "Usage: livia [-c CONFIG] [-s COMMAND] [-d]\n"
                    "       livia --greeter COMMAND [-d]\n"
                    "\n"
                    "A floating-first Wayland compositor. Keys come from CONFIG (default\n"
                    "~/.config/livia/livia.conf, written with the defaults on first start),\n"
                    "read again whenever it's saved.\n"
                    "\n"
                    "  -c, --config FILE     read the keys from FILE\n"
                    "  -s, --startup CMD     run CMD through sh once livia is up; it's ended\n"
                    "                        when livia quits\n"
                    "  -g, --greeter CMD     the login screen: run CMD alone, with no config,\n"
                    "                        no bindings but VT switching, no XWayland and no\n"
                    "                        title bars; livia exits when CMD does, as it did\n"
                    "  -d, --debug           wlroots' debug log\n"
                    "  -h, --help            show this help\n"
                    "  -v, --version         show the version\n");
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"config", required_argument, NULL, 'c'}, {"startup", required_argument, NULL, 's'},
        {"greeter", required_argument, NULL, 'g'}, {"debug", no_argument, NULL, 'd'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, 'v'},      {NULL, 0, NULL, 0},
    };
    const char *config = NULL, *startup = NULL;
    enum wlr_log_importance log = WLR_ERROR;
    int option;
    while ((option = getopt_long(argc, argv, "c:s:g:dhv", options, NULL)) != -1) {
        switch (option) {
        case 'c': config = optarg; break;
        case 's': startup = optarg; break;
        case 'g': startup = optarg; livia.greeter = true; break;
        case 'd': log = WLR_DEBUG; break;
        case 'h': usage(stdout); return 0;
        case 'v': puts("livia " VERSION); return 0;
        default: usage(stderr); return 2;
        }
    }
    if (optind < argc || (livia.greeter && config)) {
        usage(stderr);
        return 2;
    }
    wlr_log_init(log, NULL);
    wl_list_init(&livia.outputs);
    wl_list_init(&livia.windows);

    livia.display = wl_display_create();
    livia.loop = wl_display_get_event_loop(livia.display);
    livia.backend = wlr_backend_autocreate(livia.loop, &livia.session);
    if (!livia.backend) {
        fprintf(stderr, "livia: no backend: run it from a TTY or inside another compositor\n");
        return 1;
    }
    /* Nested: inside another compositor, as a window in it. Not on a TTY
       (no session), and not headless. mod then means alt. */
    if (!livia.session)
        wlr_multi_for_each_backend(livia.backend, find_nested, &livia.nested);
    if (livia.greeter) {
        config_setup_greeter();
        unsetenv("DISPLAY"); /* No XWayland, and no outer X server either. */
    }
    else if (!config_setup(config))
        return 1;
    else
        places_load();
    livia.renderer = wlr_renderer_autocreate(livia.backend);
    if (!livia.renderer) {
        fprintf(stderr, "livia: no renderer\n");
        return 1;
    }
    wlr_renderer_init_wl_shm(livia.renderer, livia.display);
    livia.allocator = wlr_allocator_autocreate(livia.backend, livia.renderer);
    if (!livia.allocator) {
        fprintf(stderr, "livia: no allocator\n");
        return 1;
    }
    livia.scene = wlr_scene_create();
    for (int i = 0; i < LAYER_COUNT; ++i)
        livia.layers[i] = wlr_scene_tree_create(&livia.scene->tree);
    livia.tags = 1;
    livia.tiling = livia.config.tiling; /* [mode] default; a reload leaves the mode alone. */
    if (wlr_renderer_get_texture_formats(livia.renderer, WLR_BUFFER_CAP_DMABUF))
        wlr_scene_set_linux_dmabuf_v1(livia.scene,
                                      wlr_linux_dmabuf_v1_create_with_renderer(livia.display, 5, livia.renderer));

    livia.compositor = wlr_compositor_create(livia.display, 6, livia.renderer);
    wlr_subcompositor_create(livia.display);
    wlr_data_device_manager_create(livia.display);
    wlr_primary_selection_v1_device_manager_create(livia.display);

    livia.layout = wlr_output_layout_create(livia.display);
    livia.layout_change.notify = layout_change;
    wl_signal_add(&livia.layout->events.change, &livia.layout_change);
    livia.scene_layout = wlr_scene_attach_output_layout(livia.scene, livia.layout);
    wlr_xdg_output_manager_v1_create(livia.display, livia.layout);
    protocols_setup();
    /* The window list before the mode, so a client binding them in order
       has the handles livia-mode-v1's urgent events name. */
    if (!lock_setup() || !workspaces_setup() || !toplevels_setup() || !mode_setup())
        return 1;
    livia.new_output.notify = new_output;
    wl_signal_add(&livia.backend->events.new_output, &livia.new_output);

    livia.xdg_shell = wlr_xdg_shell_create(livia.display, 6);
    livia.new_toplevel.notify = window_new_toplevel;
    wl_signal_add(&livia.xdg_shell->events.new_toplevel, &livia.new_toplevel);
    livia.new_popup.notify = window_new_popup;
    wl_signal_add(&livia.xdg_shell->events.new_popup, &livia.new_popup);
    livia.layer_shell = wlr_layer_shell_v1_create(livia.display, 4);
    if (!livia.layer_shell)
        return 1;
    livia.new_layer.notify = layer_new;
    wl_signal_add(&livia.layer_shell->events.new_surface, &livia.new_layer);
    /* The greeter has no title bars: the manager isn't offered at all. */
    wl_list_init(&livia.new_decoration.link);
    if (!livia.greeter) {
        livia.decoration_manager = wlr_xdg_decoration_manager_v1_create(livia.display);
        if (!livia.decoration_manager)
            return 1;
        livia.new_decoration.notify = decoration_new;
        wl_signal_add(&livia.decoration_manager->events.new_toplevel_decoration, &livia.new_decoration);
        decoration_setup();
    }

    input_setup();
    if (!games_setup() || (!livia.greeter && !xwayland_setup()))
        return 1;

    struct wl_event_source *signals[] = {
        wl_event_loop_add_signal(livia.loop, SIGINT, handle_signal, NULL),
        wl_event_loop_add_signal(livia.loop, SIGTERM, handle_signal, NULL),
        wl_event_loop_add_signal(livia.loop, SIGCHLD, handle_child, NULL),
    };
    signal(SIGPIPE, SIG_IGN);

    const char *socket = wl_display_add_socket_auto(livia.display);
    if (!socket) {
        fprintf(stderr, "livia: can't open a Wayland socket\n");
        return 1;
    }
    if (!wlr_backend_start(livia.backend)) {
        fprintf(stderr, "livia: can't start the backend\n");
        return 1;
    }
    setenv("WAYLAND_DISPLAY", socket, true);
    fprintf(stderr, "livia: running on %s\n", socket);
    /* As the session: named, and its displays handed to D-Bus and systemd
       activation, so services started on demand (xdg-desktop-portal and its
       screen sharing, files --portal) open here and pick livia's portals.
       Nested or headless it leaves the outer session's alone. */
    if (livia.session && !livia.greeter) {
        if (!getenv("XDG_CURRENT_DESKTOP"))
            setenv("XDG_CURRENT_DESKTOP", "livia", true);
        setenv("XDG_SESSION_TYPE", "wayland", true);
        /* Then portals left from a session before this one stop: they'd
           still speak to its display, gone, and xdg-desktop-portal-wlr
           with it (OBS lost its screen capture). Started again on demand,
           here. */
        spawn("dbus-update-activation-environment --systemd WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP "
              "XDG_SESSION_TYPE && systemctl --user stop xdg-desktop-portal.service "
              "xdg-desktop-portal-wlr.service xdg-desktop-portal-gtk.service 2>/dev/null");
    }
    if (startup)
        livia.startup = spawn(startup);
    if (livia.greeter && livia.startup <= 0)
        livia.greeter_status = 1, wl_display_terminate(livia.display);

    wl_display_run(livia.display);

    if (livia.startup > 0) {
        if (kill(-livia.startup, SIGTERM) < 0)
            kill(livia.startup, SIGTERM);
        while (waitpid(livia.startup, NULL, 0) < 0 && errno == EINTR)
            ;
    }
    for (size_t i = 0; i < sizeof signals / sizeof *signals; ++i)
        if (signals[i])
            wl_event_source_remove(signals[i]);
    xwayland_finish();
    games_finish();
    config_finish();
    wl_display_destroy_clients(livia.display);
    places_finish();
    decoration_finish();
    protocols_finish();
    lock_finish();
    workspaces_finish();
    wl_list_remove(&livia.new_decoration.link);
    wl_list_remove(&livia.new_layer.link);
    wl_list_remove(&livia.layout_change.link);
    wl_list_remove(&livia.new_toplevel.link);
    wl_list_remove(&livia.new_popup.link);
    wl_list_remove(&livia.new_output.link);
    input_finish();
    toplevels_finish();
    wlr_backend_destroy(livia.backend);
    wl_display_destroy(livia.display);
    wlr_scene_node_destroy(&livia.scene->tree.node);
    wlr_allocator_destroy(livia.allocator);
    wlr_renderer_destroy(livia.renderer);
    return livia.greeter ? livia.greeter_status : 0;
}
