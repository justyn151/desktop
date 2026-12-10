/* livia: a floating-first Wayland compositor on wlroots and its scene graph.
   docs/compositor-roadmap.md has the plan; this is 0.7, tiling. */
#ifndef LIVIA_H
#define LIVIA_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <wayland-server-core.h>
#include <wlr/util/box.h>
#include <xkbcommon/xkbcommon.h>

#include "desk.h"

struct wlr_surface;
struct wlr_output;
struct wlr_scene_node;
struct wlr_scene_buffer;
struct wlr_scene_rect;
struct wlr_xdg_toplevel_decoration_v1;
struct wlr_layer_surface_v1;
struct wlr_scene_tree;
struct wlr_xwayland_surface;
struct wlr_compositor;

#define TAG_COUNT 9

enum action {
    ACTION_SPAWN, ACTION_CLOSE, ACTION_QUIT, ACTION_VIEW, ACTION_TAG, ACTION_FOCUS, ACTION_SWAP,
    ACTION_FULLSCREEN, ACTION_MAXIMIZE, ACTION_ON_TOP, ACTION_STICKY, ACTION_BRIGHTNESS, ACTION_SNAP, ACTION_MINIMIZE,
    ACTION_RESTORE, ACTION_TOGGLE_MODE, ACTION_TOGGLE_FLOATING, ACTION_GAPS, ACTION_TOGGLE_GAPS,
    ACTION_TOGGLE_SPLIT, ACTION_OVERVIEW,
};

enum direction { DIRECTION_LEFT, DIRECTION_RIGHT, DIRECTION_UP, DIRECTION_DOWN };

enum split_dir { SPLIT_AUTO, SPLIT_ACROSS, SPLIT_DOWN };

struct binding {
    uint32_t mods; /* WLR_MODIFIER_*. */
    xkb_keysym_t sym;
    enum action action;
    int argument; /* A tag (0 to 8), a direction, or a step: brightness's or gaps' (+5, -2). */
    char *command; /* ACTION_SPAWN's, through sh -c. */
};

/* A setting a rule or a [monitor] may leave alone: UNSET, or false, true. */
enum { UNSET = -1 };

/* [rule]: windows matched by app ID (an X11 window's class) and title,
   either a glob with * and ?, and what they get. A later rule's settings
   win over an earlier one's. */
struct rule {
    char *app_id, *title; /* NULL matches any. */
    int floating, on_top, sticky, title_bar; /* UNSET, or false, true. */
    int width, height; /* The size; 0 when it doesn't set one. */
    int x, y; /* From the output's usable area's top-left; UNSET when it doesn't. */
    bool centred; /* position = center. */
    int tag; /* 0 to 8; UNSET. */
    char *monitor; /* An output's name; NULL. */
};

/* What every rule matching a window says, merged. */
struct rule_result {
    int floating, on_top, sticky, title_bar, tag, x, y;
    int width, height;
    bool centred;
    const char *monitor;
};

/* [monitor]: an output by name ("*" for any not named), and what it gets. */
struct monitor_rule {
    char *name;
    int enabled; /* UNSET, or false, true. */
    float scale; /* 0: the output's own. */
    int width, height; /* The mode; 0: its preferred one. */
    int refresh; /* mHz; 0: the highest at that size. */
    int x, y; /* In the layout; UNSET: placed automatically. */
    int transform; /* WL_OUTPUT_TRANSFORM_*; UNSET. */
};

/* [input]: libinput's settings for pointers and touchpads, and the
   keyboard's layout and repeat. */
struct input_config {
    bool tap_to_click, tap_and_drag, drag_lock, natural_scrolling, disable_while_typing, left_handed,
        middle_emulation;
    double pointer_speed; /* -1 to 1. */
    int accel; /* enum libinput_config_accel_profile. */
    int scroll_method; /* enum libinput_config_scroll_method. */
    int click_method; /* enum libinput_config_click_method. */
    char *layout, *variant, *options, *model; /* xkb's; NULL for its default. */
    int repeat_rate, repeat_delay;
};

struct config {
    struct binding *bindings;
    size_t count;
    uint32_t mod; /* What mod means; mod+drag moves and resizes. */
    bool tiling; /* [mode] default: what livia starts in. */
    int gap_inner, gap_outer, border_width; /* Tiling's, in logical pixels. */
    int title_height; /* livia's title bars', in logical pixels. */
    char *cursor_theme; /* [appearance] cursor_theme: an XCursor theme's name; NULL, the default. */
    int cursor_size;    /* [appearance] cursor_size, in logical pixels. */
    char *blur; /* [effects] blur: the layer namespaces blurred behind, prefixes; NULL, none. */
    struct rule *rules;
    size_t rule_count;
    struct monitor_rule *monitors;
    size_t monitor_count;
    struct input_config input;
    /* [idle]: seconds without input (and no inhibitor) before each; 0, never. */
    int idle_dim, idle_lock, idle_off, idle_suspend;
    char *lock_command; /* [idle] lock_command: what locks; NULL, nothing. */
};

/* Stacking, bottom to top. */
/* The scene, from the bottom: layer shell's background and bottom, the
   windows, layer shell's top (callia's bar), fullscreen windows over it,
   layer shell's overlay (the OSD, the launcher), the lock screen. */
enum layer {
    LAYER_BACKGROUND, LAYER_BOTTOM, LAYER_NORMAL, LAYER_FLOAT, LAYER_ON_TOP, LAYER_TOP, LAYER_FULLSCREEN, LAYER_OVERLAY,
    LAYER_LOCK, LAYER_COUNT
};

/* livia's title bars: their height, in logical pixels ([appearance]
   title_bar_height). */
#define TITLE_HEIGHT (livia.config.title_height)

/* What the pointer is over: a window's surface, or a part of its frame. */
enum part { PART_NONE, PART_SURFACE, PART_TITLE, PART_MINIMIZE, PART_MAXIMIZE, PART_CLOSE, PART_EDGE };

struct window {
    struct wl_list link; /* livia.windows, the most recently focused first. */
    struct wlr_xdg_toplevel *toplevel; /* One of the two: xdg-shell's, */
    struct wlr_xwayland_surface *xsurface; /* or X11's. */
    struct wlr_scene_tree *tree; /* At the frame's top-left: the title bar, then the surface. */
    struct wlr_scene_tree *surface; /* The app's surfaces and popups. */
    bool mapped;
    /* Where it floats: its frame (the title bar and the window's geometry,
       without shadows) in layout coordinates. Maximized and fullscreen are
       on top of it, so leaving them returns here. */
    struct wlr_box box;
    bool maximized, fullscreen, on_top, sticky;
    /* Snapped to a half or a quarter of its output: WLR_EDGE_LEFT or RIGHT,
       with TOP or BOTTOM for a quarter; 0 when it isn't. On top of the box
       too. */
    uint32_t snap;
    uint32_t tags;
    bool placed; /* Its box came from the remembered places. */
    bool mapped_before; /* X11: mapped again (a game changing modes), it keeps the size it chose. */
    bool no_title_bar; /* A rule's title_bar = false. */
    bool minimized;
    unsigned minimized_order; /* Higher for the more recently minimized. */

    /* Tiling: marked to float over the tiles (a dialog, a rule, by hand),
       else tiled at tile, in Hyprland's dwindle tree. */
    bool floating;
    struct window *split_parent; /* The window it split, NULL for a root. */
    long order; /* Among the windows that split the same one, the earlier first. */
    bool split_live; /* While tiling: a tile here or below. */
    /* Its split of split_parent's space: the share split_parent keeps, and
       which way, by its longer side unless toggle-split chose. */
    float split_ratio;
    enum split_dir split_dir;
    /* Laid out last (split_shown): the region it split, which way, where
       the first part ends and the second starts. */
    bool split_shown, split_across;
    struct wlr_box split_region;
    int split_end, split_at;
    struct wlr_box tile;
    struct wlr_scene_rect *border[4]; /* Tiled, around it. */

    /* The title bar, when the app asked livia for one (xdg-decoration). */
    struct wlr_xdg_toplevel_decoration_v1 *decoration;
    bool decorated;
    struct wlr_scene_buffer *title;
    struct wlr_scene_rect *margin; /* Invisible, around the frame: resizing. */
    enum part hover; /* The button under the pointer. */
    struct { /* What the title bar was last drawn with. */
        int width;
        float scale;
        bool focused, maximized, stale;
        enum part hover;
    } drawn;

    struct wl_listener map, unmap, commit, destroy;
    struct wl_listener request_move, request_resize, request_maximize, request_fullscreen, request_minimize;
    struct wl_listener set_title, decoration_request_mode, decoration_destroy;
    /* X11's (xwayland.c): the wl_surface comes and goes with associate. */
    struct wl_listener associate, dissociate, request_configure, request_activate, set_decorations;

    /* In the window list (toplevels.c), while mapped. */
    struct wlr_foreign_toplevel_handle_v1 *handle;
    struct wlr_ext_foreign_toplevel_handle_v1 *ext_handle;
    struct wlr_output *handle_output; /* The output the handle was last said to be on. */
    /* For capturing it (a window switcher's thumbnails): a scene of its
       own showing its surfaces, made at the first request, so it can be
       captured while hidden, minimized or on another tag. */
    struct wlr_scene *capture_scene;
    struct wlr_ext_image_capture_source_v1 *capture_source;
    struct wl_listener handle_maximize, handle_minimize, handle_activate, handle_fullscreen, handle_close;
    bool urgent; /* Asked for focus without the user's say: shown, not focused. */
    int placed_workspace, placed_floating; /* Last sent in livia-mode-v1's place; -1 for none yet. */
    /* X11: fullscreen the old way, without _NET_WM_STATE_FULLSCREEN: no
       decorations and a size and place covering a whole output (ETS2). */
    bool legacy_fullscreen;
    /* X11, while resized by the user: a size sent that the app hasn't drawn
       yet, and the one wanted since, sent once it has (no swapchain rebuilt
       on every motion). */
    bool resize_waiting;
    int resize_want_width, resize_want_height;
    long resize_sent_ms;
};

/* What's under a point. */
struct hit {
    struct window *window; /* NULL for nothing. */
    enum part part;
    struct wlr_surface *surface; /* PART_SURFACE: the surface, and the point on it. */
    double sx, sy;
    uint32_t edges; /* PART_EDGE: WLR_EDGE_*. */
};

struct output {
    struct wl_list link;
    struct wlr_output *wlr_output;
    struct wlr_scene_output *scene_output;
    struct wl_list layers; /* Its layer surfaces, layer.c's. */
    struct wlr_box usable; /* What their exclusive zones leave for windows. */
    bool positioned; /* At a [monitor] position, not placed automatically. */
    bool idle_off; /* Turned off by [idle] screen_off_after; on again at the next input. */
    struct wl_listener frame, request_state, destroy;
};

enum grab { GRAB_NONE, GRAB_MOVE, GRAB_RESIZE, GRAB_SPLIT, GRAB_SWAP };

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
    struct wlr_compositor *compositor;
    struct wlr_xdg_decoration_manager_v1 *decoration_manager;
    struct wlr_layer_shell_v1 *layer_shell;
    struct wlr_layer_surface_v1 *layer_focus; /* A layer surface with the keyboard. */
    struct window *focused; /* The active window, keyboard or not. */
    bool locked; /* The session lock is up (0.5). */
    struct wlr_cursor *cursor;
    struct wlr_xcursor_manager *cursor_manager;
    struct wlr_seat *seat;
    struct wlr_keyboard_group *keyboards;
    struct wl_list devices; /* input.c's: the backend's keyboards and pointers, for [input]. */
    struct wl_list outputs, windows;
    bool nested; /* Inside another compositor: mod means alt. */
    uint32_t tags; /* The tag shown, on every output: one bit. */
    unsigned minimized_count;
    struct window *hover; /* The window whose title bar button is under the pointer. */
    struct { /* A title bar button pressed: it acts if released over itself. */
        struct window *window;
        enum part part;
    } press;
    struct { /* The last click on a title bar, for double clicks. */
        struct window *window;
        uint32_t time;
    } title_click;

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
        struct window *split_across, *split_down; /* GRAB_SPLIT: the lines dragged. */
    } grab;

    /* The surface a button went down on: it keeps the pointer, outside
       it too, until the last button is up (Wayland's implicit grab), so a
       drag can leave it (a slider, a selection, the bar's modules). */
    struct {
        struct wlr_surface *surface;
        double x, y; /* Its origin in the layout, then. */
    } held;

    /* Tiling: the mode, and Hyprland's dwindle. */
    bool tiling;
    long next_order;
    int gap_change; /* Added to the config's gaps by the gaps keys. */
    bool gaps_off;
    struct config config;
    char *config_path;
    int watch_fd; /* The fd the event loop polls for the config's watch. */
    struct wl_event_source *watch_source;
    pid_t startup; /* -s's command, ended with livia. */
    bool greeter; /* --greeter: the login screen, ending with its command. */
    int greeter_status; /* That command's exit status, livia's own. */

    struct wl_listener new_output, layout_change, new_input, new_toplevel, new_popup, new_decoration, new_layer;
    struct wl_listener cursor_motion, cursor_motion_absolute, cursor_button, cursor_axis, cursor_frame;
    struct wl_listener request_cursor, request_selection, request_primary_selection;
    struct wl_listener key, modifiers, new_virtual_keyboard, new_virtual_pointer;
};

extern struct livia livia;

/* window.c */
void window_new_toplevel(struct wl_listener *listener, void *data);
void window_new_popup(struct wl_listener *listener, void *data);
struct window *window_at(double lx, double ly, struct hit *hit);
struct window *window_from_toplevel(struct wlr_xdg_toplevel *toplevel);
struct window *window_from_surface(struct wlr_surface *surface);
struct wlr_surface *window_wlr_surface(const struct window *window);
const char *window_title(const struct window *window);
const char *window_app_id(const struct window *window);
void window_close(struct window *window);
void window_resize(struct window *window, int width, int height);
void window_show(struct window *window, struct window *parent, int width, int height, bool maximized,
                 bool fullscreen);
void window_hide(struct window *window, bool remember);
void window_committed(struct window *window, int width, int height);
void window_title_changed(struct window *window);
void window_free(struct window *window);
bool window_tiled(const struct window *window);
int window_border(const struct window *window);
int window_box_title(const struct window *window);
void window_layout(void);
void window_set_floating(struct window *window, bool floating);
void window_toggle_mode(void);
void window_set_mode(bool tiling);
void window_gaps(int step);
void window_toggle_split(void);
void window_swap_tiles(struct window *a, struct window *b);
bool window_splits_near(const struct window *window, double x, double y, struct window **across,
                        struct window **down);
void window_split_drag(struct window *split, double pos);
void window_toggle_gaps(void);
void window_hover(struct window *window);
void window_float_from_tile(struct window *window);

/* mode.c: livia-mode-v1, the mode for callia. */
bool mode_setup(void);
void mode_changed(void);
void mode_urgent(struct window *window);
void mode_window_added(struct window *window);
void mode_places(void);
void mode_covers(void);

bool toplevels_setup(void);
void toplevels_finish(void);
void toplevels_add(struct window *window);
void toplevels_remove(struct window *window);
void toplevels_sync(void);
void toplevels_output_gone(struct wlr_output *output);
void window_set_urgent(struct window *window, bool urgent);

/* games.c: pointer constraints, relative pointer, tearing. */
struct wlr_pointer_motion_event;
bool games_setup(void);
void games_finish(void);
void games_pointer_focus(struct wlr_surface *surface);
bool games_motion(struct wlr_pointer_motion_event *event, double *dx, double *dy);
bool games_tearing(struct wlr_output *output);

/* xwayland.c: X11 windows, XWayland started when the first X11 app connects. */
bool xwayland_setup(void);
void xwayland_cursor(void);
void xwayland_finish(void);
void window_arrange_all(void);
bool window_surface_visible(struct wlr_surface *surface);
bool window_covers(const struct wlr_box *box);
void window_activate(struct window *window);
struct wlr_box output_usable(struct wlr_output *output);
int window_title_height(const struct window *window);
void window_set_minimized(struct window *window, bool minimized);
void window_restore_minimized(void);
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
void window_title_height_changed(int old);
void window_set_sticky(struct window *window, bool sticky);
void window_view(int tag);
void window_tag(struct window *window, int tag);
void window_focus_direction(enum direction direction);
void window_swap_direction(enum direction direction);

/* input.c */
void input_setup(void);
void input_finish(void);
void input_configure(const struct config *old);
void input_cursor_theme(void);
/* The greeter's keyboard, as livia-mode-v1 version 4 sets it: the keymap
   (empty strings are xkb's defaults), the layout in use, Num Lock. */
void input_set_keymap(const char *layout, const char *variant, const char *options);
void input_set_layout(uint32_t index);
void input_set_numlock(bool on);
void input_pointer_focus(uint32_t time);
void input_grab(struct window *window, enum grab mode, uint32_t edges, bool swallow_release);
void input_grab_end(void);
void input_keyboard_enter(struct wlr_surface *surface);

/* livia.c */
void output_place(struct wlr_output *wlr_output, int x, int y, bool automatic);
void outputs_configure(void);

/* config.c */
bool config_setup(const char *path);
void config_setup_greeter(void);
void config_finish(void);
const struct binding *config_binding(uint32_t mods, xkb_keysym_t sym);
void config_rules(const char *app_id, const char *title, struct rule_result *result);
const struct monitor_rule *config_monitor(const char *name);

/* protocols.c: the desktop's other protocols. */
void protocols_setup(void);
void protocols_finish(void);
void protocols_activity(void);
void protocols_idle_check(void);
void protocols_idle_configure(void);
void protocols_outputs_changed(void);

/* workspaces.c: the tags as workspaces, for callia (dwl-ipc-unstable-v2)
   and others (ext-workspace-v1). */
bool workspaces_setup(void);
void workspaces_finish(void);
void workspaces_changed(void);
void workspaces_pointer_moved(void);
void workspaces_output_new(struct wlr_output *output);
void workspaces_output_gone(struct wlr_output *output);

/* lock.c: ext-session-lock-v1. */
bool lock_setup(void);
void lock_finish(void);
void lock_arrange(void);

/* blur.c: blur behind layer surfaces. */
struct blur_surface;
typedef void (*blur_layer_fn)(void *data, struct wlr_layer_surface_v1 *layer, struct wlr_scene_tree *tree, bool shown,
                              struct blur_surface **slot);
void blur_frame(struct output *output);
void blur_output_destroy(struct output *output);
void blur_surface_free(struct blur_surface **surface);
bool blur_wants(const char *namespace);
struct wlr_buffer *blur_buffer_create(int width, int height);

/* overview.c: Super + Tab's zoomed-out windows. */
bool overview_open(void);
void overview_toggle(void);
void overview_close(struct window *chosen);
void overview_frame(struct output *output);
bool overview_motion(double x, double y);
bool overview_click(double x, double y);
bool overview_key(uint32_t sym);

/* layer.c: the layer shell. */
bool layers_blurred(struct output *output);
void layers_blur(struct output *output, blur_layer_fn fn, void *data);
void layer_new(struct wl_listener *listener, void *data);
void layers_arrange(struct output *output);
void layers_close(struct output *output);
void layer_refocus(void);
void layer_click(struct wlr_surface *surface);
bool layer_popup_box(struct wlr_surface *parent, struct wlr_box *box);
bool layer_box(struct wlr_surface *surface, struct wlr_box *box);
struct wlr_scene_tree *layer_popup_parent(struct wlr_surface *parent);

/* decoration.c: title bars, through xdg-decoration. */
void decoration_setup(void);
void decoration_finish(void);
void decoration_new(struct wl_listener *listener, void *data);
void decoration_configure(struct window *window);
void decoration_update(struct window *window);
void decoration_forget(struct window *window);
enum part decoration_hit(struct window *window, struct wlr_scene_node *node, double sx, double sy, uint32_t *edges);
void decoration_hover(struct window *window, enum part part);
void decoration_press(const struct hit *hit, uint32_t time);
bool decoration_release(const struct hit *hit);

/* title.c: drawing a title bar. */
struct title_look {
    const char *text;
    bool focused, maximized;
    enum part hover;
    const DeskPalette *palette;
};
void title_draw(uint32_t *pixels, int width, int height, float scale, const struct title_look *look);
void title_finish(void);
enum part title_part(int width, double x);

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
