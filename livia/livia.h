/* livia: a floating-first Wayland compositor on wlroots and its scene graph.
   docs/compositor-roadmap.md has the plan; this is 0.1, the skeleton. */
#ifndef LIVIA_H
#define LIVIA_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <wayland-server-core.h>
#include <xkbcommon/xkbcommon.h>

struct wlr_surface;

enum action { ACTION_SPAWN, ACTION_CLOSE, ACTION_QUIT };

struct binding {
    uint32_t mods; /* WLR_MODIFIER_*. */
    xkb_keysym_t sym;
    enum action action;
    char *command; /* ACTION_SPAWN's, through sh -c. */
};

struct config {
    struct binding *bindings;
    size_t count;
};

struct window {
    struct wl_list link; /* livia.windows, the most recently focused first. */
    struct wlr_xdg_toplevel *toplevel;
    struct wlr_scene_tree *tree;
    bool mapped;
    struct wl_listener map, unmap, commit, destroy;
    struct wl_listener request_move, request_resize, request_maximize, request_fullscreen;
};

struct output {
    struct wl_list link;
    struct wlr_output *wlr_output;
    struct wlr_scene_output *scene_output;
    struct wl_listener frame, request_state, destroy;
};

struct livia {
    struct wl_display *display;
    struct wl_event_loop *loop;
    struct wlr_backend *backend;
    struct wlr_session *session; /* NULL when nested. */
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_scene *scene;
    struct wlr_scene_output_layout *scene_layout;
    struct wlr_output_layout *layout;
    struct wlr_xdg_shell *xdg_shell;
    struct wlr_cursor *cursor;
    struct wlr_xcursor_manager *cursor_manager;
    struct wlr_seat *seat;
    struct wlr_keyboard_group *keyboards;
    struct wl_list outputs, windows;
    bool nested; /* Inside another compositor: mod means alt. */

    struct config config;
    char *config_path;
    int watch_fd; /* The fd the event loop polls for the config's watch. */
    struct wl_event_source *watch_source;
    pid_t startup; /* -s's command, ended with livia. */

    struct wl_listener new_output, new_input, new_toplevel, new_popup;
    struct wl_listener cursor_motion, cursor_motion_absolute, cursor_button, cursor_axis, cursor_frame;
    struct wl_listener request_cursor, request_selection, request_primary_selection;
    struct wl_listener key, modifiers, new_virtual_keyboard, new_virtual_pointer;
};

extern struct livia livia;

/* window.c */
void window_new_toplevel(struct wl_listener *listener, void *data);
void window_new_popup(struct wl_listener *listener, void *data);
struct window *window_at(double lx, double ly, struct wlr_surface **surface, double *sx, double *sy);
void window_focus(struct window *window);
struct window *window_focused(void);

/* input.c */
void input_setup(void);
void input_finish(void);
void input_pointer_focus(uint32_t time);

/* config.c */
bool config_setup(const char *path);
void config_finish(void);
const struct binding *config_binding(uint32_t mods, xkb_keysym_t sym);

/* livia.c */
pid_t spawn(const char *command);

#endif
