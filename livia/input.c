/* Keyboards, pointers and the seat: bindings, focus on click, the cursor. */
#include "livia.h"

#include <libinput.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-server-protocol.h>
#include <wlr/backend.h>
#include <wlr/backend/libinput.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_group.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>

/* Keys a binding took: their releases don't go to the client either. */
static bool consumed[256];

/* Keyboard */

static bool run_binding(const struct binding *binding)
{
    struct window *window = window_focused();
    switch (binding->action) {
    case ACTION_SPAWN: spawn(binding->command); return true;
    case ACTION_QUIT: wl_display_terminate(livia.display); return true;
    case ACTION_VIEW: window_view(binding->argument); return true;
    case ACTION_FOCUS: window_focus_direction((enum direction)binding->argument); return true;
    case ACTION_SWAP: window_swap_direction((enum direction)binding->argument); return true;
    case ACTION_SNAP:
        if (!livia.grab.window)
            window_snap_direction((enum direction)binding->argument);
        return true;
    case ACTION_BRIGHTNESS: brightness(binding->argument); return true;
    case ACTION_RESTORE: window_restore_minimized(); return true;
    case ACTION_TOGGLE_MODE: window_toggle_mode(); return true;
    case ACTION_GAPS: window_gaps(binding->argument); return true;
    case ACTION_TOGGLE_GAPS: window_toggle_gaps(); return true;
    case ACTION_TOGGLE_SPLIT: window_toggle_split(); return true;
    case ACTION_OVERVIEW: overview_toggle(); return true;
    default: break;
    }
    if (!window || livia.grab.window == window)
        return true; /* The rest act on the focused window, and not mid-drag. */
    switch (binding->action) {
    case ACTION_CLOSE: window_close(window); break;
    case ACTION_TAG: window_tag(window, binding->argument); break;
    case ACTION_FULLSCREEN: window_set_fullscreen(window, !window->fullscreen); break;
    case ACTION_MAXIMIZE: window_set_maximized(window, !window->maximized); break;
    case ACTION_ON_TOP: window_set_on_top(window, !window->on_top); break;
    case ACTION_STICKY: window_set_sticky(window, !window->sticky); break;
    case ACTION_MINIMIZE: window_set_minimized(window, true); break;
    case ACTION_TOGGLE_FLOATING: window_set_floating(window, !window->floating); break;
    default: break;
    }
    return true;
}

/* Ctrl+Alt+F1 to F12 on a real session. The keymap gives them as their own syms. */
static bool switch_vt(xkb_keysym_t sym)
{
    if (!livia.session || sym < XKB_KEY_XF86Switch_VT_1 || sym > XKB_KEY_XF86Switch_VT_12)
        return false;
    wlr_session_change_vt(livia.session, sym - XKB_KEY_XF86Switch_VT_1 + 1);
    return true;
}

static bool handle_binding(struct wlr_keyboard *keyboard, uint32_t keycode)
{
    /* Matched as the key is without Shift (mod+shift+1, not mod+exclam), then as it is. */
    uint32_t mods = wlr_keyboard_get_modifiers(keyboard) &
                    (WLR_MODIFIER_SHIFT | WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO);
    xkb_layout_index_t layout = xkb_state_key_get_layout(keyboard->xkb_state, keycode);
    const xkb_keysym_t *syms;
    for (xkb_level_index_t level = 0; level < 2; ++level) {
        int count = xkb_keymap_key_get_syms_by_level(keyboard->keymap, keycode, layout, level, &syms);
        if (count < 1)
            continue;
        xkb_keysym_t sym = xkb_keysym_to_lower(syms[0]);
        const struct binding *binding = config_binding(mods, sym);
        if (binding)
            return run_binding(binding);
    }
    int count = xkb_state_key_get_syms(keyboard->xkb_state, keycode, &syms);
    return count > 0 && switch_vt(syms[0]);
}

static bool vt_binding(struct wlr_keyboard *keyboard, uint32_t keycode)
{
    const xkb_keysym_t *syms;
    int count = xkb_state_key_get_syms(keyboard->xkb_state, keycode, &syms);
    return count > 0 && switch_vt(syms[0]);
}

/* A modifier key's bit, or 0 for any other key. */
static uint32_t modifier_of(xkb_keysym_t sym)
{
    switch (sym) {
    case XKB_KEY_Super_L: case XKB_KEY_Super_R: return WLR_MODIFIER_LOGO;
    case XKB_KEY_Alt_L: case XKB_KEY_Alt_R: return WLR_MODIFIER_ALT;
    case XKB_KEY_Control_L: case XKB_KEY_Control_R: return WLR_MODIFIER_CTRL;
    case XKB_KEY_Shift_L: case XKB_KEY_Shift_R: return WLR_MODIFIER_SHIFT;
    default: return 0;
    }
}

/* A modifier tapped alone ("super = spawn ..."): pressed with nothing else
   held, let go before another key or a click. */
static uint32_t tap_mod;

static void tap_key(struct wlr_keyboard *keyboard, struct wlr_keyboard_key_event *event)
{
    xkb_keysym_t sym = xkb_state_key_get_one_sym(keyboard->xkb_state, event->keycode + 8);
    uint32_t mod = modifier_of(sym);
    if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        uint32_t held = wlr_keyboard_get_modifiers(keyboard) &
                        (WLR_MODIFIER_SHIFT | WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO);
        tap_mod = mod && !(held & ~mod) ? mod : 0;
        return;
    }
    if (mod && mod == tap_mod && !livia.locked) {
        const struct binding *binding = config_binding(mod, XKB_KEY_NoSymbol);
        if (binding)
            run_binding(binding);
    }
    tap_mod = 0;
}

static void keyboard_key(struct wlr_keyboard *keyboard, struct wlr_keyboard_key_event *event)
{
    protocols_activity();
    uint32_t code = event->keycode;
    tap_key(keyboard, event);
    /* Locked, only VT switching: no binding reaches past the locker. */
    if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED &&
        (livia.locked ? vt_binding(keyboard, code + 8)
                      : handle_binding(keyboard, code + 8) ||
                            overview_key(xkb_state_key_get_one_sym(keyboard->xkb_state, code + 8)))) {
        if (code < sizeof consumed)
            consumed[code] = true;
        return;
    }
    if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED && code < sizeof consumed && consumed[code]) {
        consumed[code] = false;
        return;
    }
    wlr_seat_set_keyboard(livia.seat, keyboard);
    wlr_seat_keyboard_notify_key(livia.seat, event->time_msec, event->keycode, event->state);
}

static void keyboard_modifiers(struct wlr_keyboard *keyboard)
{
    wlr_seat_set_keyboard(livia.seat, keyboard);
    wlr_seat_keyboard_notify_modifiers(livia.seat, &keyboard->modifiers);
}

static void group_key(struct wl_listener *listener, void *data)
{
    keyboard_key(&livia.keyboards->keyboard, data);
}

static void group_modifiers(struct wl_listener *listener, void *data)
{
    keyboard_modifiers(&livia.keyboards->keyboard);
}

/* A virtual keyboard (zwp_virtual_keyboard_v1, for tests and on-screen
   keyboards) brings its own keymap, so it isn't in the group. */
struct virtual_keyboard {
    struct wlr_keyboard *keyboard;
    struct wl_listener key, modifiers, destroy;
};

static void virtual_key(struct wl_listener *listener, void *data)
{
    struct virtual_keyboard *virtual = wl_container_of(listener, virtual, key);
    keyboard_key(virtual->keyboard, data);
}

static void virtual_modifiers(struct wl_listener *listener, void *data)
{
    struct virtual_keyboard *virtual = wl_container_of(listener, virtual, modifiers);
    keyboard_modifiers(virtual->keyboard);
}

static void virtual_destroy(struct wl_listener *listener, void *data)
{
    struct virtual_keyboard *virtual = wl_container_of(listener, virtual, destroy);
    if (livia.seat->keyboard_state.keyboard == virtual->keyboard)
        wlr_seat_set_keyboard(livia.seat, &livia.keyboards->keyboard);
    wl_list_remove(&virtual->key.link);
    wl_list_remove(&virtual->modifiers.link);
    wl_list_remove(&virtual->destroy.link);
    free(virtual);
}

static void new_virtual_keyboard(struct wl_listener *listener, void *data)
{
    struct wlr_virtual_keyboard_v1 *keyboard = data;
    struct virtual_keyboard *virtual = calloc(1, sizeof *virtual);
    if (!virtual)
        return;
    virtual->keyboard = &keyboard->keyboard;
    virtual->key.notify = virtual_key;
    wl_signal_add(&keyboard->keyboard.events.key, &virtual->key);
    virtual->modifiers.notify = virtual_modifiers;
    wl_signal_add(&keyboard->keyboard.events.modifiers, &virtual->modifiers);
    virtual->destroy.notify = virtual_destroy;
    wl_signal_add(&keyboard->keyboard.base.events.destroy, &virtual->destroy);
    wlr_seat_set_capabilities(livia.seat, livia.seat->capabilities | WL_SEAT_CAPABILITY_KEYBOARD);
}

static void new_virtual_pointer(struct wl_listener *listener, void *data)
{
    struct wlr_virtual_pointer_v1_new_pointer_event *event = data;
    wlr_cursor_attach_input_device(livia.cursor, &event->new_pointer->pointer.base);
}

/* Pointer */

/* The surface under the pointer gets it; over the background, the default cursor. */
static const char *resize_cursor(uint32_t edges);

/* The keyboard to a surface, with the keys held now; NULL for none. */
void input_keyboard_enter(struct wlr_surface *surface)
{
    if (!surface) {
        wlr_seat_keyboard_notify_clear_focus(livia.seat);
        return;
    }
    struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(livia.seat);
    if (keyboard)
        wlr_seat_keyboard_notify_enter(livia.seat, surface, keyboard->keycodes, keyboard->num_keycodes,
                                       &keyboard->modifiers);
    else
        wlr_seat_keyboard_notify_enter(livia.seat, surface, NULL, 0, NULL);
}

void input_pointer_focus(uint32_t time)
{
    if (livia.grab.mode != GRAB_NONE)
        return; /* The window being dragged doesn't see the pointer. */
    if (livia.held.surface) {
        struct wlr_seat_pointer_state *pointer = &livia.seat->pointer_state;
        if (pointer->button_count > 0 && pointer->focused_surface == livia.held.surface) {
            if (time)
                wlr_seat_pointer_notify_motion(livia.seat, time, livia.cursor->x - livia.held.x,
                                               livia.cursor->y - livia.held.y);
            return;
        }
        livia.held.surface = NULL; /* Let go, or gone. */
    }
    struct hit hit;
    window_at(livia.cursor->x, livia.cursor->y, &hit);
    if (time)
        window_hover(hit.window); /* Only for the pointer's own motion. */
    decoration_hover(hit.window, hit.part);
    if (!hit.surface) {
        /* Nothing, or a title bar or the edge around one. */
        wlr_cursor_set_xcursor(livia.cursor, livia.cursor_manager,
                               hit.part == PART_EDGE ? resize_cursor(hit.edges) : "default");
        wlr_seat_pointer_clear_focus(livia.seat);
        games_pointer_focus(NULL);
        return;
    }
    wlr_seat_pointer_notify_enter(livia.seat, hit.surface, hit.sx, hit.sy);
    wlr_seat_pointer_notify_motion(livia.seat, time, hit.sx, hit.sy);
    games_pointer_focus(hit.surface);
}

/* Moving and resizing */

static const char *resize_cursor(uint32_t edges)
{
    switch (edges) {
    case WLR_EDGE_TOP: return "n-resize";
    case WLR_EDGE_BOTTOM: return "s-resize";
    case WLR_EDGE_LEFT: return "w-resize";
    case WLR_EDGE_RIGHT: return "e-resize";
    case WLR_EDGE_TOP | WLR_EDGE_LEFT: return "nw-resize";
    case WLR_EDGE_TOP | WLR_EDGE_RIGHT: return "ne-resize";
    case WLR_EDGE_BOTTOM | WLR_EDGE_LEFT: return "sw-resize";
    default: return "se-resize";
    }
}

/* A maximized, fullscreen or snapped window moved goes back to its box once
   the pointer has really moved. Maximized or fullscreen, one can't be
   resized; snapped, it floats where it is first. */
void input_grab(struct window *window, enum grab mode, uint32_t edges, bool swallow_release)
{
    if (mode == GRAB_MOVE && window_tiled(window)) {
        /* Tiled, as in Hyprland: dropped on another tile, they trade places. */
        window_focus(window);
        livia.grab.mode = GRAB_SWAP;
        livia.grab.window = window;
        livia.grab.swallow_release = swallow_release;
        wlr_seat_pointer_clear_focus(livia.seat);
        wlr_cursor_set_xcursor(livia.cursor, livia.cursor_manager, "grabbing");
        return;
    }
    window_float_from_tile(window);
    if (mode == GRAB_RESIZE) {
        if (window->maximized || window->fullscreen)
            return;
        window_float_in_place(window);
    }
    window_focus(window);
    livia.grab.mode = mode;
    livia.grab.window = window;
    livia.grab.x = livia.cursor->x, livia.grab.y = livia.cursor->y;
    livia.grab.box = window->box;
    livia.grab.edges = edges;
    livia.grab.swallow_release = swallow_release;
    livia.grab.moved = false;
    livia.grab.zone = 0;
    wlr_seat_pointer_clear_focus(livia.seat);
    wlr_cursor_set_xcursor(livia.cursor, livia.cursor_manager, mode == GRAB_MOVE ? "grabbing" : resize_cursor(edges));
}

void input_grab_end(void)
{
    /* An X11 window's last size, held back while it drew the one before. */
    struct window *resized = livia.grab.mode == GRAB_RESIZE ? livia.grab.window : NULL;
    if (livia.grab.outline)
        wlr_scene_node_destroy(&livia.grab.outline->node);
    livia.grab.outline = NULL;
    livia.grab.mode = GRAB_NONE;
    livia.grab.window = NULL;
    livia.grab.zone = 0;
    livia.grab.split_across = livia.grab.split_down = NULL;
    if (resized && resized->xsurface && resized->resize_waiting) {
        resized->resize_waiting = false;
        window_resize(resized, resized->resize_want_width, resized->resize_want_height);
    }
}

#define DRAG_THRESHOLD 4 /* Pixels the pointer moves before a press is a drag. */

/* The tile a dragged tile would trade places with, under the pointer. */
static struct window *swap_target(void)
{
    struct hit hit;
    struct window *target = window_at(livia.cursor->x, livia.cursor->y, &hit);
    return target && target != livia.grab.window && window_tiled(target) ? target : NULL;
}

/* The zone a dragged window snaps to, or the tile a dragged tile swaps
   with, shaded under it while the button's held. */
static void show_zone(struct window *window)
{
    struct wlr_box shown;
    struct window *target = livia.grab.mode == GRAB_SWAP ? swap_target() : NULL;
    if (target) {
        shown = target->tile;
        livia.grab.zone = 1;
        window = target;
    } else {
        /* Snapping is floating mode's; tiling has the tiles. */
        livia.grab.zone = livia.tiling ? 0 : window_snap_zone(livia.cursor->x, livia.cursor->y, &shown);
    }
    if (!livia.grab.zone) {
        if (livia.grab.outline)
            wlr_scene_node_set_enabled(&livia.grab.outline->node, false);
        return;
    }
    if (!livia.grab.outline) {
        static const float colour[4] = {0.65f * 0.3f, 0.78f * 0.3f, 1.0f * 0.3f, 0.3f}; /* Premultiplied. */
        livia.grab.outline = wlr_scene_rect_create(window->tree->node.parent, 0, 0, colour);
        if (!livia.grab.outline)
            return;
    }
    struct wlr_scene_node *node = &livia.grab.outline->node;
    if (node->parent != window->tree->node.parent)
        wlr_scene_node_reparent(node, window->tree->node.parent);
    wlr_scene_node_place_below(node, &window->tree->node);
    wlr_scene_rect_set_size(livia.grab.outline, shown.width, shown.height);
    wlr_scene_node_set_position(node, shown.x, shown.y);
    wlr_scene_node_set_enabled(node, true);
}

static void grab_motion(void)
{
    struct window *window = livia.grab.window;
    if (livia.grab.mode == GRAB_SWAP) {
        show_zone(window);
        return;
    }
    if (livia.grab.mode == GRAB_SPLIT) {
        if (livia.grab.split_across)
            window_split_drag(livia.grab.split_across, livia.cursor->x);
        if (livia.grab.split_down)
            window_split_drag(livia.grab.split_down, livia.cursor->y);
        return;
    }
    int dx = (int)(livia.cursor->x - livia.grab.x), dy = (int)(livia.cursor->y - livia.grab.y);
    struct wlr_box from = livia.grab.box;
    if (livia.grab.mode == GRAB_MOVE) {
        if (!livia.grab.moved) {
            if (abs(dx) < DRAG_THRESHOLD && abs(dy) < DRAG_THRESHOLD)
                return;
            livia.grab.moved = true;
            if (window->maximized || window->fullscreen || window->snap) {
                window_restore_under(window, livia.grab.x, livia.grab.y);
                from = livia.grab.box = window->box;
            }
        }
        int x = from.x + dx, y = from.y + dy;
        window_resist(window, &from, &x, &y);
        /* Its top stays where it can be held again: not under a bar along
           the top (the output's usable area, less the layer surfaces'
           exclusive zones), nor down past one along the bottom. */
        struct wlr_output *output = output_at(livia.cursor->x, livia.cursor->y);
        if (output) {
            struct wlr_box usable = output_usable(output);
            int hold = window_title_height(window) > 0 ? window_title_height(window) : 32;
            if (y > usable.y + usable.height - hold)
                y = usable.y + usable.height - hold;
            if (y < usable.y)
                y = usable.y;
        }
        window->box.x = x, window->box.y = y;
        window_position(window);
        show_zone(window);
        return;
    }
    /* Resizing: the size asked for; the window's commit moves the left or top edge. */
    uint32_t edges = livia.grab.edges;
    int width = from.width + (edges & WLR_EDGE_RIGHT ? dx : edges & WLR_EDGE_LEFT ? -dx : 0);
    int height = from.height + (edges & WLR_EDGE_BOTTOM ? dy : edges & WLR_EDGE_TOP ? -dy : 0);
    /* The frame's height, less the title bar: the window's. */
    window_resize(window, width, height - window_title_height(window));
}

static void cursor_moved(uint32_t time)
{
    protocols_activity();
    workspaces_pointer_moved();
    if (overview_motion(livia.cursor->x, livia.cursor->y))
        return;
    if (livia.grab.mode != GRAB_NONE)
        grab_motion();
    else
        input_pointer_focus(time);
}

static void cursor_motion(struct wl_listener *listener, void *data)
{
    struct wlr_pointer_motion_event *event = data;
    double dx = event->delta_x, dy = event->delta_y;
    if (games_motion(event, &dx, &dy)) /* Not while a game has the pointer locked. */
        wlr_cursor_move(livia.cursor, &event->pointer->base, dx, dy);
    cursor_moved(event->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *listener, void *data)
{
    struct wlr_pointer_motion_absolute_event *event = data;
    wlr_cursor_warp_absolute(livia.cursor, &event->pointer->base, event->x, event->y);
    cursor_moved(event->time_msec);
}

/* mod with a click: the left button moves, the right resizes from the
   nearest corner. */
static bool mod_click(struct window *window, uint32_t button)
{
    struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(livia.seat);
    uint32_t mods = keyboard ? wlr_keyboard_get_modifiers(keyboard) : 0;
    if (!window || !livia.config.mod || (mods & livia.config.mod) != livia.config.mod)
        return false;
    if (button == BTN_LEFT) {
        input_grab(window, GRAB_MOVE, 0, true);
        return true;
    }
    if (button == BTN_MIDDLE) {
        window_set_floating(window, !window->floating);
        return true;
    }
    if (button == BTN_RIGHT) {
        if (window->maximized || window->fullscreen)
            return false;
        if (window_tiled(window)) {
            /* Tiled, as in Hyprland: the lines at its nearest edges move. */
            struct window *across, *down;
            if (!window_splits_near(window, livia.cursor->x, livia.cursor->y, &across, &down))
                return false;
            window_focus(window);
            livia.grab.mode = GRAB_SPLIT;
            livia.grab.window = window;
            livia.grab.split_across = across, livia.grab.split_down = down;
            livia.grab.swallow_release = true;
            wlr_seat_pointer_clear_focus(livia.seat);
            wlr_cursor_set_xcursor(livia.cursor, livia.cursor_manager,
                                   across && down ? "move" : across ? "col-resize" : "row-resize");
            return true;
        }
        window_float_from_tile(window);
        window_float_in_place(window);
        double x = livia.cursor->x - window->box.x, y = livia.cursor->y - window->box.y;
        uint32_t edges = (x < window->box.width / 2.0 ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT) |
                         (y < window->box.height / 2.0 ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM);
        input_grab(window, GRAB_RESIZE, edges, true);
        return livia.grab.mode == GRAB_RESIZE;
    }
    return false;
}

static void cursor_button(struct wl_listener *listener, void *data)
{
    protocols_activity();
    struct wlr_pointer_button_event *event = data;
    tap_mod = 0; /* Super + click isn't a tap. */
    if (event->state == WL_POINTER_BUTTON_STATE_RELEASED && livia.grab.mode != GRAB_NONE) {
        bool swallow = livia.grab.swallow_release;
        struct window *window = livia.grab.window;
        uint32_t zone = livia.grab.mode == GRAB_MOVE ? livia.grab.zone : 0;
        struct window *target = livia.grab.mode == GRAB_SWAP ? swap_target() : NULL;
        input_grab_end();
        if (target)
            window_swap_tiles(window, target);
        if (zone)
            window_snap(window, zone, output_at(livia.cursor->x, livia.cursor->y));
        input_pointer_focus(event->time_msec);
        if (swallow)
            return;
    } else if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
        struct hit hit;
        window_at(livia.cursor->x, livia.cursor->y, &hit);
        if (decoration_release(&hit))
            return;
    } else if (overview_open()) {
        if (event->state == WL_POINTER_BUTTON_STATE_PRESSED)
            overview_click(livia.cursor->x, livia.cursor->y);
        return;
    } else if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
        /* Click to focus and raise: the click goes to the window as well,
           unless it's on livia's title bar. */
        struct hit hit;
        struct window *window = window_at(livia.cursor->x, livia.cursor->y, &hit);
        if (mod_click(window, event->button))
            return;
        if (window)
            window_focus(window);
        else
            layer_click(hit.surface);
        if (window && hit.part != PART_SURFACE) {
            if (event->button == BTN_LEFT)
                decoration_press(&hit, event->time_msec);
            return;
        }
        if (!livia.held.surface && hit.surface && hit.surface == livia.seat->pointer_state.focused_surface) {
            livia.held.surface = hit.surface;
            livia.held.x = livia.cursor->x - hit.sx, livia.held.y = livia.cursor->y - hit.sy;
        }
    }
    wlr_seat_pointer_notify_button(livia.seat, event->time_msec, event->button, event->state);
    if (livia.held.surface && livia.seat->pointer_state.button_count == 0) {
        /* The last button up: the pointer goes back to what's under it. */
        livia.held.surface = NULL;
        input_pointer_focus(event->time_msec);
    }
}

static void cursor_axis(struct wl_listener *listener, void *data)
{
    protocols_activity();
    struct wlr_pointer_axis_event *event = data;
    wlr_seat_pointer_notify_axis(livia.seat, event->time_msec, event->orientation, event->delta,
                                 event->delta_discrete, event->source, event->relative_direction);
}

static void cursor_frame(struct wl_listener *listener, void *data)
{
    wlr_seat_pointer_notify_frame(livia.seat);
}

/* The seat */

static void request_cursor(struct wl_listener *listener, void *data)
{
    struct wlr_seat_pointer_request_set_cursor_event *event = data;
    if (event->seat_client == livia.seat->pointer_state.focused_client)
        wlr_cursor_set_surface(livia.cursor, event->surface, event->hotspot_x, event->hotspot_y);
}

static void request_selection(struct wl_listener *listener, void *data)
{
    struct wlr_seat_request_set_selection_event *event = data;
    wlr_seat_set_selection(livia.seat, event->source, event->serial);
}

static void request_primary_selection(struct wl_listener *listener, void *data)
{
    struct wlr_seat_request_set_primary_selection_event *event = data;
    wlr_seat_set_primary_selection(livia.seat, event->source, event->serial);
}

static void seat_capabilities(void)
{
    uint32_t caps = WL_SEAT_CAPABILITY_POINTER; /* There's always a cursor. */
    if (!wl_list_empty(&livia.keyboards->devices))
        caps |= WL_SEAT_CAPABILITY_KEYBOARD;
    wlr_seat_set_capabilities(livia.seat, caps);
}

/* A keyboard or pointer from the backend, kept for [input] on save. */
struct device {
    struct wl_list link; /* livia.devices */
    struct wlr_input_device *device;
    struct wl_listener destroy;
};

/* libinput's settings, from [input], on a pointer or touchpad. */
static void pointer_configure(struct wlr_input_device *device)
{
    if (!wlr_input_device_is_libinput(device))
        return;
    struct libinput_device *li = wlr_libinput_get_device_handle(device);
    const struct input_config *c = &livia.config.input;
    if (libinput_device_config_tap_get_finger_count(li)) {
        libinput_device_config_tap_set_enabled(li, c->tap_to_click ? LIBINPUT_CONFIG_TAP_ENABLED
                                                                   : LIBINPUT_CONFIG_TAP_DISABLED);
        libinput_device_config_tap_set_drag_enabled(li, c->tap_and_drag ? LIBINPUT_CONFIG_DRAG_ENABLED
                                                                        : LIBINPUT_CONFIG_DRAG_DISABLED);
        libinput_device_config_tap_set_drag_lock_enabled(li, c->drag_lock ? LIBINPUT_CONFIG_DRAG_LOCK_ENABLED
                                                                          : LIBINPUT_CONFIG_DRAG_LOCK_DISABLED);
        libinput_device_config_tap_set_button_map(li, LIBINPUT_CONFIG_TAP_MAP_LRM);
    }
    if (libinput_device_config_scroll_has_natural_scroll(li))
        libinput_device_config_scroll_set_natural_scroll_enabled(li, c->natural_scrolling);
    if (libinput_device_config_dwt_is_available(li))
        libinput_device_config_dwt_set_enabled(li, c->disable_while_typing ? LIBINPUT_CONFIG_DWT_ENABLED
                                                                           : LIBINPUT_CONFIG_DWT_DISABLED);
    if (libinput_device_config_left_handed_is_available(li))
        libinput_device_config_left_handed_set(li, c->left_handed);
    if (libinput_device_config_middle_emulation_is_available(li))
        libinput_device_config_middle_emulation_set_enabled(li, c->middle_emulation
                                                                    ? LIBINPUT_CONFIG_MIDDLE_EMULATION_ENABLED
                                                                    : LIBINPUT_CONFIG_MIDDLE_EMULATION_DISABLED);
    if (libinput_device_config_scroll_get_methods(li) & (uint32_t)c->scroll_method || !c->scroll_method)
        libinput_device_config_scroll_set_method(li, (enum libinput_config_scroll_method)c->scroll_method);
    if (libinput_device_config_click_get_methods(li) & (uint32_t)c->click_method || !c->click_method)
        libinput_device_config_click_set_method(li, (enum libinput_config_click_method)c->click_method);
    if (libinput_device_config_accel_is_available(li)) {
        libinput_device_config_accel_set_profile(li, (enum libinput_config_accel_profile)c->accel);
        libinput_device_config_accel_set_speed(li, c->pointer_speed);
    }
}

/* The keymap [input] asks for; NULL when xkb can't make it. */
static struct xkb_keymap *keymap_from_config(void)
{
    const struct input_config *c = &livia.config.input;
    struct xkb_rule_names names = {.layout = c->layout, .variant = c->variant, .options = c->options,
                                   .model = c->model};
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!context)
        return NULL;
    struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    xkb_context_unref(context);
    return keymap;
}

static bool same_string(const char *a, const char *b)
{
    return a == b || (a && b && strcmp(a, b) == 0);
}

/* [input] saved: every pointer configured again, the keymap made again
   if the layout changed (a wrong one keeps the keymap there was). */
void input_configure(const struct config *old)
{
    struct device *device;
    wl_list_for_each(device, &livia.devices, link)
        if (device->device->type == WLR_INPUT_DEVICE_POINTER)
            pointer_configure(device->device);
    const struct input_config *c = &livia.config.input, *was = &old->input;
    const struct xkb_keymap *keymap_before = livia.keyboards->keyboard.keymap;
    if (!same_string(c->layout, was->layout) || !same_string(c->variant, was->variant) ||
        !same_string(c->options, was->options) || !same_string(c->model, was->model)) {
        struct xkb_keymap *keymap = keymap_from_config();
        if (keymap) {
            /* A group's keyboards all have its keymap: out, changed, back in. */
            wl_list_for_each(device, &livia.devices, link) {
                if (device->device->type != WLR_INPUT_DEVICE_KEYBOARD)
                    continue;
                struct wlr_keyboard *keyboard = wlr_keyboard_from_input_device(device->device);
                wlr_keyboard_group_remove_keyboard(livia.keyboards, keyboard);
                wlr_keyboard_set_keymap(keyboard, keymap);
            }
            wlr_keyboard_set_keymap(&livia.keyboards->keyboard, keymap);
            wl_list_for_each(device, &livia.devices, link)
                if (device->device->type == WLR_INPUT_DEVICE_KEYBOARD)
                    wlr_keyboard_group_add_keyboard(livia.keyboards, wlr_keyboard_from_input_device(device->device));
            xkb_keymap_unref(keymap);
        } else {
            fprintf(stderr, "livia: xkb has no keymap for layout %s%s%s; the keyboard stays as it was\n",
                    c->layout ? c->layout : "(default)", c->variant ? " variant " : "", c->variant ? c->variant : "");
        }
    }
    bool repeat = c->repeat_rate != was->repeat_rate || c->repeat_delay != was->repeat_delay;
    if (repeat)
        wlr_keyboard_set_repeat_info(&livia.keyboards->keyboard, c->repeat_rate, c->repeat_delay);
    /* The real keyboards' settings: the seat's keyboard again (a virtual
       one typed last keeps its own), so the windows have them now. */
    if (repeat || livia.keyboards->keyboard.keymap != keymap_before)
        wlr_seat_set_keyboard(livia.seat, &livia.keyboards->keyboard);
}

void input_set_keymap(const char *layout, const char *variant, const char *options)
{
    struct config old = livia.config; /* input_configure reads only old.input. */
    const char *given[3] = {layout, variant, options};
    char **slots[3] = {&livia.config.input.layout, &livia.config.input.variant, &livia.config.input.options};
    char *before[3];
    for (int i = 0; i < 3; ++i) {
        before[i] = *slots[i];
        *slots[i] = given[i] && given[i][0] ? strdup(given[i]) : NULL;
    }
    input_configure(&old);
    for (int i = 0; i < 3; ++i)
        free(before[i]);
}

/* A keyboard's locked modifiers and group, as given: the group's
   keyboards first, so a key typed on one doesn't bring the old back, then
   the group itself, which tells the seat. */
static void set_state(uint32_t locked, uint32_t group)
{
    struct device *device;
    wl_list_for_each(device, &livia.devices, link) {
        if (device->device->type != WLR_INPUT_DEVICE_KEYBOARD)
            continue;
        struct wlr_keyboard *keyboard = wlr_keyboard_from_input_device(device->device);
        wlr_keyboard_notify_modifiers(keyboard, keyboard->modifiers.depressed, keyboard->modifiers.latched, locked,
                                      group);
    }
    struct wlr_keyboard *keyboard = &livia.keyboards->keyboard;
    wlr_keyboard_notify_modifiers(keyboard, keyboard->modifiers.depressed, keyboard->modifiers.latched, locked, group);
}

void input_set_layout(uint32_t index)
{
    struct wlr_keyboard *keyboard = &livia.keyboards->keyboard;
    if (keyboard->keymap && index < xkb_keymap_num_layouts(keyboard->keymap))
        set_state(keyboard->modifiers.locked, index);
}

void input_set_numlock(bool on)
{
    struct wlr_keyboard *keyboard = &livia.keyboards->keyboard;
    xkb_mod_index_t num = keyboard->keymap ? xkb_keymap_mod_get_index(keyboard->keymap, XKB_MOD_NAME_NUM)
                                           : XKB_MOD_INVALID;
    if (num == XKB_MOD_INVALID)
        return;
    uint32_t locked = on ? keyboard->modifiers.locked | 1u << num : keyboard->modifiers.locked & ~(1u << num);
    set_state(locked, keyboard->modifiers.group);
}

static void device_destroy(struct wl_listener *listener, void *data)
{
    struct device *device = wl_container_of(listener, device, destroy);
    wl_list_remove(&device->destroy.link);
    wl_list_remove(&device->link);
    free(device);
}

static void new_input(struct wl_listener *listener, void *data)
{
    struct wlr_input_device *device = data;
    switch (device->type) {
    case WLR_INPUT_DEVICE_KEYBOARD: {
        struct wlr_keyboard *keyboard = wlr_keyboard_from_input_device(device);
        wlr_keyboard_set_keymap(keyboard, livia.keyboards->keyboard.keymap);
        wlr_keyboard_group_add_keyboard(livia.keyboards, keyboard);
        break;
    }
    case WLR_INPUT_DEVICE_POINTER:
        pointer_configure(device);
        wlr_cursor_attach_input_device(livia.cursor, device);
        break;
    default: return;
    }
    struct device *kept = calloc(1, sizeof *kept);
    if (kept) {
        kept->device = device;
        kept->destroy.notify = device_destroy;
        wl_signal_add(&device->events.destroy, &kept->destroy);
        wl_list_insert(&livia.devices, &kept->link);
    }
    seat_capabilities();
}

#define LISTEN(signal, listener, function)                                                                             \
    do {                                                                                                               \
        (listener)->notify = (function);                                                                               \
        wl_signal_add((signal), (listener));                                                                           \
    } while (0)

/* [appearance]'s cursor theme and size: livia's own cursor, the shapes it
   draws for clients (cursor-shape-v1), X's, and the environment of what's
   started from now on (XCURSOR_THEME, XCURSOR_SIZE). */
void input_cursor_theme(void)
{
    const char *theme = livia.config.cursor_theme;
    int size = livia.config.cursor_size > 0 ? livia.config.cursor_size : 24;
    struct wlr_xcursor_manager *made = wlr_xcursor_manager_create(theme, (uint32_t)size);
    if (!made)
        return;
    if (theme)
        setenv("XCURSOR_THEME", theme, true);
    else
        unsetenv("XCURSOR_THEME");
    char number[16];
    snprintf(number, sizeof number, "%d", size);
    setenv("XCURSOR_SIZE", number, true);
    struct wlr_xcursor_manager *old = livia.cursor_manager;
    livia.cursor_manager = made;
    if (old) {
        /* The cursor holds on to its manager: moved off the old one first.
           A client's own cursor surface comes back on its next enter. */
        wlr_cursor_set_xcursor(livia.cursor, made, "default");
        wlr_xcursor_manager_destroy(old);
        xwayland_cursor();
    }
}

void input_setup(void)
{
    livia.cursor = wlr_cursor_create();
    wlr_cursor_attach_output_layout(livia.cursor, livia.layout);
    livia.cursor_manager = NULL;
    input_cursor_theme();
    LISTEN(&livia.cursor->events.motion, &livia.cursor_motion, cursor_motion);
    LISTEN(&livia.cursor->events.motion_absolute, &livia.cursor_motion_absolute, cursor_motion_absolute);
    LISTEN(&livia.cursor->events.button, &livia.cursor_button, cursor_button);
    LISTEN(&livia.cursor->events.axis, &livia.cursor_axis, cursor_axis);
    LISTEN(&livia.cursor->events.frame, &livia.cursor_frame, cursor_frame);

    livia.seat = wlr_seat_create(livia.display, "seat0");
    LISTEN(&livia.seat->events.request_set_cursor, &livia.request_cursor, request_cursor);
    LISTEN(&livia.seat->events.request_set_selection, &livia.request_selection, request_selection);
    LISTEN(&livia.seat->events.request_set_primary_selection, &livia.request_primary_selection,
           request_primary_selection);

    /* Every keyboard in one group, so the seat has one keyboard with one keymap. */
    livia.keyboards = wlr_keyboard_group_create();
    wl_list_init(&livia.devices);
    struct xkb_keymap *keymap = keymap_from_config();
    if (!keymap) {
        fprintf(stderr, "livia: xkb has no keymap for the [input] layout; the default one instead\n");
        struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        keymap = xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
        xkb_context_unref(context);
    }
    wlr_keyboard_set_keymap(&livia.keyboards->keyboard, keymap);
    xkb_keymap_unref(keymap);
    wlr_keyboard_set_repeat_info(&livia.keyboards->keyboard, livia.config.input.repeat_rate,
                                 livia.config.input.repeat_delay);
    LISTEN(&livia.keyboards->keyboard.events.key, &livia.key, group_key);
    LISTEN(&livia.keyboards->keyboard.events.modifiers, &livia.modifiers, group_modifiers);
    wlr_seat_set_keyboard(livia.seat, &livia.keyboards->keyboard);

    struct wlr_virtual_keyboard_manager_v1 *keyboards = wlr_virtual_keyboard_manager_v1_create(livia.display);
    LISTEN(&keyboards->events.new_virtual_keyboard, &livia.new_virtual_keyboard, new_virtual_keyboard);
    struct wlr_virtual_pointer_manager_v1 *pointers = wlr_virtual_pointer_manager_v1_create(livia.display);
    LISTEN(&pointers->events.new_virtual_pointer, &livia.new_virtual_pointer, new_virtual_pointer);

    LISTEN(&livia.backend->events.new_input, &livia.new_input, new_input);
    seat_capabilities();
}

void input_finish(void)
{
    wl_list_remove(&livia.new_input.link);
    struct device *device, *next;
    wl_list_for_each_safe(device, next, &livia.devices, link) {
        wl_list_remove(&device->destroy.link);
        wl_list_remove(&device->link);
        free(device);
    }
    wl_list_remove(&livia.new_virtual_keyboard.link);
    wl_list_remove(&livia.new_virtual_pointer.link);
    wl_list_remove(&livia.cursor_motion.link);
    wl_list_remove(&livia.cursor_motion_absolute.link);
    wl_list_remove(&livia.cursor_button.link);
    wl_list_remove(&livia.cursor_axis.link);
    wl_list_remove(&livia.cursor_frame.link);
    wl_list_remove(&livia.request_cursor.link);
    wl_list_remove(&livia.request_selection.link);
    wl_list_remove(&livia.request_primary_selection.link);
    wl_list_remove(&livia.key.link);
    wl_list_remove(&livia.modifiers.link);
    wlr_keyboard_group_destroy(livia.keyboards);
    wlr_xcursor_manager_destroy(livia.cursor_manager);
    wlr_cursor_destroy(livia.cursor);
}
