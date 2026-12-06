/* ext-session-lock-v1, for lock. Locked, an opaque cover hides every output
   and the locker's surfaces go over it, one per output, with the keyboard.
   Only an unlock takes the cover away: a locker that crashes leaves the
   session locked and covered, and a new one can take over. */
#define _GNU_SOURCE
#include "livia.h"

#include <stdlib.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/util/log.h>

#define LISTEN(signal, listener, handler) ((listener)->notify = (handler), wl_signal_add((signal), (listener)))

struct lock_surface {
    struct wlr_session_lock_surface_v1 *wlr;
    struct wlr_scene_tree *tree;
    struct wl_listener map, destroy;
};

static struct {
    struct wlr_session_lock_manager_v1 *manager;
    struct wlr_session_lock_v1 *lock; /* NULL locked, when the locker is gone. */
    struct wlr_scene_rect *cover;
    struct wl_listener new_lock, new_surface, unlock, destroy;
} l;

/* Every lock surface at its output, the size of it, and the cover over all. */
void lock_arrange(void)
{
    if (!livia.locked)
        return;
    struct wlr_box all;
    wlr_output_layout_get_box(livia.layout, NULL, &all);
    wlr_scene_node_set_position(&l.cover->node, all.x, all.y);
    wlr_scene_rect_set_size(l.cover, all.width, all.height);
    if (!l.lock)
        return;
    struct wlr_session_lock_surface_v1 *wlr;
    wl_list_for_each(wlr, &l.lock->surfaces, link) {
        struct lock_surface *surface = wlr->data;
        struct wlr_box box;
        wlr_output_layout_get_box(livia.layout, wlr->output, &box);
        if (surface && !wlr_box_empty(&box)) {
            wlr_scene_node_set_position(&surface->tree->node, box.x, box.y);
            wlr_session_lock_surface_v1_configure(wlr, (uint32_t)box.width, (uint32_t)box.height);
        }
    }
}

/* The keyboard to the lock surface under the pointer, or the first. */
static void lock_focus(void)
{
    if (!l.lock)
        return;
    struct wlr_output *under = output_at(livia.cursor->x, livia.cursor->y);
    struct wlr_session_lock_surface_v1 *wlr, *chosen = NULL;
    wl_list_for_each(wlr, &l.lock->surfaces, link) {
        if (!wlr->surface->mapped)
            continue;
        if (!chosen || wlr->output == under)
            chosen = wlr;
    }
    if (chosen)
        input_keyboard_enter(chosen->surface);
}

static void surface_map(struct wl_listener *listener, void *data)
{
    struct wlr_surface *focused = livia.seat->keyboard_state.focused_surface;
    if (!focused || !wlr_session_lock_surface_v1_try_from_wlr_surface(focused))
        lock_focus();
    input_pointer_focus(0);
}

static void surface_destroy(struct wl_listener *listener, void *data)
{
    struct lock_surface *surface = wl_container_of(listener, surface, destroy);
    wl_list_remove(&surface->map.link);
    wl_list_remove(&surface->destroy.link);
    wlr_scene_node_destroy(&surface->tree->node);
    surface->wlr->data = NULL;
    bool had_keyboard = livia.seat->keyboard_state.focused_surface == surface->wlr->surface;
    free(surface);
    if (had_keyboard && livia.locked)
        lock_focus();
}

static void new_surface(struct wl_listener *listener, void *data)
{
    struct wlr_session_lock_surface_v1 *wlr = data;
    struct lock_surface *surface = calloc(1, sizeof *surface);
    if (!surface)
        return;
    surface->wlr = wlr;
    surface->tree = wlr_scene_subsurface_tree_create(livia.layers[LAYER_LOCK], wlr->surface);
    if (!surface->tree) {
        free(surface);
        return;
    }
    wlr->data = surface;
    LISTEN(&wlr->surface->events.map, &surface->map, surface_map);
    LISTEN(&wlr->events.destroy, &surface->destroy, surface_destroy);
    lock_arrange();
}

static void lock_forget(void)
{
    wl_list_remove(&l.new_surface.link);
    wl_list_remove(&l.unlock.link);
    wl_list_remove(&l.destroy.link);
    l.lock = NULL;
}

static void unlock(struct wl_listener *listener, void *data)
{
    lock_forget();
    livia.locked = false;
    wlr_scene_node_set_enabled(&l.cover->node, false);
    wlr_log(WLR_DEBUG, "livia: %s", "unlocked");
    /* The keyboard back where it was: a layer surface, or the window. */
    livia.layer_focus = NULL;
    layer_refocus();
    input_pointer_focus(0);
}

/* The locker gone without unlocking: still locked, the cover stays. */
static void lock_destroy(struct wl_listener *listener, void *data)
{
    lock_forget();
    input_keyboard_enter(NULL);
    wlr_log(WLR_ERROR, "livia: %s", "the locker quit without unlocking; still locked until another unlocks");
}

static void new_lock(struct wl_listener *listener, void *data)
{
    struct wlr_session_lock_v1 *lock = data;
    if (l.lock) {
        wlr_session_lock_v1_destroy(lock); /* Locked by another already. */
        return;
    }
    input_grab_end();
    l.lock = lock;
    livia.locked = true;
    LISTEN(&lock->events.new_surface, &l.new_surface, new_surface);
    LISTEN(&lock->events.unlock, &l.unlock, unlock);
    LISTEN(&lock->events.destroy, &l.destroy, lock_destroy);
    wlr_scene_node_set_enabled(&l.cover->node, true);
    lock_arrange();
    input_keyboard_enter(NULL);
    wlr_session_lock_v1_send_locked(lock);
    wlr_log(WLR_DEBUG, "livia: %s", "locked");
}

bool lock_setup(void)
{
    static const float black[4] = {0, 0, 0, 1};
    if (!(l.cover = wlr_scene_rect_create(livia.layers[LAYER_LOCK], 0, 0, black)) ||
        !(l.manager = wlr_session_lock_manager_v1_create(livia.display)))
        return false;
    wlr_scene_node_set_enabled(&l.cover->node, false);
    LISTEN(&l.manager->events.new_lock, &l.new_lock, new_lock);
    return true;
}

void lock_finish(void)
{
    if (l.lock)
        lock_forget();
    if (l.manager)
        wl_list_remove(&l.new_lock.link);
    l.manager = NULL;
}
