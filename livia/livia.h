/* livia: a floating-first Wayland compositor on wlroots and its scene graph.
   docs/compositor-roadmap.md has the plan; this is 0.2, floating. */
#ifndef LIVIA_H
#define LIVIA_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <wayland-server-core.h>
#include <wlr/util/box.h>
#include <xkbcommon/xkbcommon.h>

struct wlr_surface;
struct wlr_output;

#define TAG_COUNT 9

enum action {
    ACTION_SPAWN, ACTION_CLOSE, ACTION_QUIT, ACTION_VIEW, ACTION_TAG, ACTION_FOCUS, ACTION_SWAP,
    ACTION_FULLSCREEN, ACTION_MAXIMIZE, ACTION_ON_TOP, ACTION_STICKY, ACTION_BRIGHTNESS, ACTION_SNAP,
};

enum direction { DIRECTION_LEFT, DIRECTION_RIGHT, DIRECTION_UP, DIRECTION_DOWN };

struct binding {
    uint32_t mods; /* WLR_MODIFIER_*. */
    xkb_keysym_t sym;
    enum action action;
    int argument; /* A tag (0 to 8), a direction, or brightness's percent. */
    char *command; /* ACTION_SPAWN's, through sh -c. */
};

struct config {
    struct binding *bindings;
    size_t count;
    uint32_t mod; /* What mod means; mod+drag moves and resizes. */
};

/* Stacking, bottom to top. */
enum layer { LAYER_NORMAL, LAYER_ON_TOP, LAYER_FULLSCREEN, LAYER_COUNT };

struct window {
    struct wl_list link; /* livia.windows, the most recently focused first. */
    struct wlr_xdg_toplevel *toplevel;
    struct wlr_scene_tree *tree;
    bool mapped;
    /* Where it floats: its geometry (without shadows) in layout coordinates.
       Maximized and fullscreen are on top of it, so leaving them returns here. */
    struct wlr_box box;
    bool maximized, fullscreen, on_top, sticky;
    /* Snapped to a half or a quarter of its output: WLR_EDGE_LEFT or RIGHT,
       with TOP or BOTTOM for a quarter; 0 when it isn't. On top of the box
       too. */
    uint32_t snap;
    uint32_t tags;
    bool placed; /* Its box came from the remembered places. */
    struct wl_listener map, unmap, commit, destroy;
    struct wl_listener request_move, request_resize, request_maximize, request_fullscreen;
};

struct output {
    struct wl_list link;
    struct wlr_output *wlr_output;
    struct wlr_scene_output *scene_output;
    struct wl_listener frame, request_state, destroy;
};

enum grab { GRAB_NONE, GRAB_MOVE, GRAB_RESIZE };

/* A drag's snap zone, beside the edges: the top edge maximizes. */
#define SNAP_MAXIMIZE (1u << 8)

struct livia {
    struct wl_display *display;
    struct wl_event_loop *loop;
    struct wlr_backend *backend;
    struct wlr_session *session; /* NULL when nested. */
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_scene *scene;
    struct wlr_scene_tree *layers[LAYER_COUNT];
    struct wlr_scene_output_layout *scene_layout;
    struct wlr_output_layout *layout;
    struct wlr_xdg_shell *xdg_shell;
    struct wlr_cursor *cursor;
    struct wlr_xcursor_manager *cursor_manager;
    struct wlr_seat *seat;
    struct wlr_keyboard_group *keyboards;
    struct wl_list outputs, windows;
    bool nested; /* Inside another compositor: mod means alt. */
    uint32_t tags; /* The tag shown, on every output: one bit. */

    /* A move or resize under way. */
    struct {
        enum grab mode;
        struct window *window;
        double x, y; /* The pointer where it started. */
        struct wlr_box box; /* The window's box then. */
        uint32_t edges; /* WLR_EDGE_*, resizing. */
        bool swallow_release; /* Started by mod+click: the release isn't the window's. */
        bool moved; /* Past the few pixels that make a click a drag. */
        uint32_t zone; /* Moving: where it snaps if let go now, or 0. */
        struct wlr_scene_rect *outline; /* That zone, shown. */
    } grab;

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
void window_arrange(struct window *window);
void window_position(struct window *window);
struct wlr_box window_target(const struct window *window);
void window_float_in_place(struct window *window);
void window_restore_under(struct window *window, double x, double y);
uint32_t window_snap_zone(double x, double y, struct wlr_box *shown);
void window_snap(struct window *window, uint32_t zone, struct wlr_output *output);
void window_snap_direction(enum direction direction);
void window_resist(const struct window *window, const struct wlr_box *from, int *x, int *y);
void window_set_maximized(struct window *window, bool maximized);
void window_set_fullscreen(struct window *window, bool fullscreen);
void window_set_on_top(struct window *window, bool on_top);
void window_set_sticky(struct window *window, bool sticky);
void window_view(int tag);
void window_tag(struct window *window, int tag);
void window_focus_direction(enum direction direction);
void window_swap_direction(enum direction direction);

/* input.c */
void input_setup(void);
void input_finish(void);
void input_pointer_focus(uint32_t time);
void input_grab(struct window *window, enum grab mode, uint32_t edges, bool swallow_release);
void input_grab_end(void);

/* config.c */
bool config_setup(const char *path);
void config_finish(void);
const struct binding *config_binding(uint32_t mods, xkb_keysym_t sym);

/* places.c: where each app's window was last, by app ID. */
void places_load(void);
bool places_find(const char *app_id, struct wlr_box *box);
void places_remember(const char *app_id, const struct wlr_box *box);
void places_finish(void);

/* livia.c */
pid_t spawn(const char *command);
void brightness(int percent);
struct wlr_output *output_at(double lx, double ly);

#endif
