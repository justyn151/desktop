/* For games: the pointer locked or confined to a surface (pointer
   constraints), the mouse's motion as it is (relative pointer), and tearing
   for a fullscreen window that asks for it (tearing control). Direct scanout
   is the scene's own, whenever a fullscreen window covers the output. */
#define _GNU_SOURCE
#include "livia.h"

#include <stdlib.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_tearing_control_v1.h>
#include <wlr/util/region.h>

#define LISTEN(signal, listener, handler) ((listener)->notify = (handler), wl_signal_add((signal), (listener)))

struct constraint {
    struct wlr_pointer_constraint_v1 *wlr;
    struct wl_listener destroy;
};

static struct {
    struct wlr_relative_pointer_manager_v1 *relative;
    struct wlr_pointer_constraints_v1 *constraints;
    struct wlr_pointer_constraint_v1 *active;
    struct wlr_tearing_control_manager_v1 *tearing;
    struct wl_listener new_constraint;
} g;

/* A lock let go: the pointer goes where the app last said it was. Told so,
   unless it's being destroyed. */
static void deactivate(bool tell)
{
    struct wlr_pointer_constraint_v1 *c = g.active;
    if (!c)
        return;
    g.active = NULL;
    struct window *window = window_from_surface(c->surface);
    if (c->type == WLR_POINTER_CONSTRAINT_V1_LOCKED && c->current.cursor_hint.enabled && window && window->surface) {
        int x, y;
        wlr_scene_node_coords(&window->surface->node, &x, &y);
        wlr_cursor_warp(livia.cursor, NULL, x + c->current.cursor_hint.x, y + c->current.cursor_hint.y);
        wlr_seat_pointer_warp(livia.seat, c->current.cursor_hint.x, c->current.cursor_hint.y);
    }
    if (tell)
        wlr_pointer_constraint_v1_send_deactivated(c);
}

static void activate(struct wlr_pointer_constraint_v1 *c)
{
    if (g.active == c)
        return;
    deactivate(true);
    g.active = c;
    if (c)
        wlr_pointer_constraint_v1_send_activated(c);
}

/* The surface under the pointer changed: its constraint, if it has one,
   takes hold. */
void games_pointer_focus(struct wlr_surface *surface)
{
    activate(surface && g.constraints
                 ? wlr_pointer_constraints_v1_constraint_for_surface(g.constraints, surface, livia.seat)
                 : NULL);
}

/* The mouse moved by dx, dy: the motion goes to the app as it is, and the
   cursor moves as far as a constraint lets it. False when it's locked. */
bool games_motion(struct wlr_pointer_motion_event *event, double *dx, double *dy)
{
    if (g.relative)
        wlr_relative_pointer_manager_v1_send_relative_motion(g.relative, livia.seat, (uint64_t)event->time_msec * 1000,
                                                             event->delta_x, event->delta_y, event->unaccel_dx,
                                                             event->unaccel_dy);
    struct wlr_pointer_constraint_v1 *c = g.active;
    if (!c || livia.grab.mode != GRAB_NONE || livia.seat->pointer_state.focused_surface != c->surface)
        return true;
    if (c->type == WLR_POINTER_CONSTRAINT_V1_LOCKED)
        return false;
    double sx = livia.seat->pointer_state.sx, sy = livia.seat->pointer_state.sy, x, y;
    if (wlr_region_confine(&c->region, sx, sy, sx + *dx, sy + *dy, &x, &y))
        *dx = x - sx, *dy = y - sy;
    return true;
}

/* Whether the output shows a fullscreen window that asks to tear: the
   focused one, as games are. */
bool games_tearing(struct wlr_output *output)
{
    struct window *window = window_focused();
    if (!g.tearing || !window || !window->mapped || !window->fullscreen || window->minimized)
        return false;
    struct wlr_box box = window_target(window);
    if (output_at(box.x + box.width / 2.0, box.y + box.height / 2.0) != output)
        return false;
    return wlr_tearing_control_manager_v1_surface_hint_from_surface(g.tearing, window_wlr_surface(window)) ==
           WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC;
}

static void constraint_destroy(struct wl_listener *listener, void *data)
{
    struct constraint *constraint = wl_container_of(listener, constraint, destroy);
    if (g.active == constraint->wlr)
        deactivate(false);
    wl_list_remove(&constraint->destroy.link);
    free(constraint);
}

static void new_constraint(struct wl_listener *listener, void *data)
{
    struct wlr_pointer_constraint_v1 *wlr = data;
    struct constraint *constraint = calloc(1, sizeof *constraint);
    if (!constraint)
        return;
    constraint->wlr = wlr;
    LISTEN(&wlr->events.destroy, &constraint->destroy, constraint_destroy);
    if (livia.seat->pointer_state.focused_surface == wlr->surface)
        activate(wlr);
}

bool games_setup(void)
{
    if (!(g.relative = wlr_relative_pointer_manager_v1_create(livia.display)) ||
        !(g.constraints = wlr_pointer_constraints_v1_create(livia.display)) ||
        !(g.tearing = wlr_tearing_control_manager_v1_create(livia.display, 1)))
        return false;
    LISTEN(&g.constraints->events.new_constraint, &g.new_constraint, new_constraint);
    return true;
}

void games_finish(void)
{
    if (g.constraints)
        wl_list_remove(&g.new_constraint.link);
    g.constraints = NULL;
    g.relative = NULL;
    g.tearing = NULL;
    g.active = NULL;
}
