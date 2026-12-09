/* The overview (Super + Tab, the overview action): every window in view on
   the output under the pointer, zoomed out into a grid over a dimmed
   desktop, live. A click on one (or Return on the one picked with the
   arrows) brings it forward; Escape, a click elsewhere or Super + Tab again
   leaves. callia's bar stays above it.

   wlr_scene can't scale a tree, and sizing a window's surfaces by hand
   fights the app's own commits; so each window is drawn again, whenever
   something on the output changed, into a buffer of livia's own, which
   the overview shows at any size. The windows zoom from where they are
   into the grid and back. */
#define _GNU_SOURCE
#include "livia.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/render/allocator.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#define DURATION 0.28 /* Seconds, zooming out or back in. */
#define GAP 32        /* Between the windows, and round the grid. */

struct shown {
    struct window *window;
    struct wl_listener destroy;
    struct wlr_buffer *buffer;
    struct wlr_scene_buffer *node;
    struct wlr_box from, to; /* Where it is, where it goes in the grid, in layout coordinates. */
    struct wlr_box extent;   /* Its buffers' bounds from its tree's corner. */
};

static struct {
    bool open, closing;
    struct output *output;
    struct wlr_scene_tree *tree;
    struct wlr_scene_rect *backdrop, *ring;
    struct shown *shown;
    size_t count;
    int picked; /* -1: none. */
    struct window *chosen; /* Brought forward once it's zoomed back. */
    double start;          /* When the zoom began. */
} o = {.picked = -1};

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

bool overview_open(void)
{
    return o.open;
}

/* A window's buffers, drawn into its own buffer. */

struct extent_walk {
    int x, y;
    struct wlr_box *box;
    bool any;
};

static void buffer_box(struct wlr_scene_buffer *buffer, int *w, int *h)
{
    *w = buffer->dst_width ? buffer->dst_width : buffer->WLR_PRIVATE.buffer_width;
    *h = buffer->dst_height ? buffer->dst_height : buffer->WLR_PRIVATE.buffer_height;
    if (!buffer->dst_width && (buffer->transform & WL_OUTPUT_TRANSFORM_90)) {
        int swap = *w;
        *w = *h;
        *h = swap;
    }
}

static void extent_add(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
    struct extent_walk *e = data;
    int w, h;
    buffer_box(buffer, &w, &h);
    if (w <= 0 || h <= 0)
        return;
    struct wlr_box b = {sx - e->x, sy - e->y, w, h};
    if (!e->any) {
        *e->box = b;
        e->any = true;
        return;
    }
    int x2 = e->box->x + e->box->width > b.x + b.width ? e->box->x + e->box->width : b.x + b.width;
    int y2 = e->box->y + e->box->height > b.y + b.height ? e->box->y + e->box->height : b.y + b.height;
    e->box->x = e->box->x < b.x ? e->box->x : b.x;
    e->box->y = e->box->y < b.y ? e->box->y : b.y;
    e->box->width = x2 - e->box->x;
    e->box->height = y2 - e->box->y;
}

struct draw_walk {
    struct wlr_render_pass *pass;
    int x, y; /* The extent's corner in layout coordinates. */
    double scale;
};

static void draw_buffer(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
    struct draw_walk *d = data;
    if (!buffer->buffer)
        return;
    struct wlr_client_buffer *client = wlr_client_buffer_get(buffer->buffer);
    struct wlr_texture *texture = client ? client->texture : buffer->WLR_PRIVATE.texture;
    if (!texture)
        return;
    int w, h;
    buffer_box(buffer, &w, &h);
    float alpha = buffer->opacity;
    wlr_render_pass_add_texture(d->pass, &(struct wlr_render_texture_options){
        .texture = texture,
        .src_box = buffer->src_box,
        .dst_box = {.x = (int)lround((sx - d->x) * d->scale), .y = (int)lround((sy - d->y) * d->scale),
                    .width = (int)lround(w * d->scale), .height = (int)lround(h * d->scale)},
        .alpha = &alpha,
        .transform = buffer->transform,
        .filter_mode = WLR_SCALE_FILTER_BILINEAR,
    });
}

static void shown_draw(struct shown *s)
{
    int tx, ty;
    if (!wlr_scene_node_coords(&s->window->tree->node, &tx, &ty))
        return;
    struct extent_walk e = {.x = tx, .y = ty, .box = &s->extent};
    wlr_scene_node_for_each_buffer(&s->window->tree->node, extent_add, &e);
    if (!e.any)
        return;
    double scale = o.output->wlr_output->scale;
    int w = (int)lround(s->extent.width * scale), h = (int)lround(s->extent.height * scale);
    if (w <= 0 || h <= 0)
        return;
    if (s->buffer && (s->buffer->width != w || s->buffer->height != h)) {
        wlr_buffer_drop(s->buffer);
        s->buffer = NULL;
    }
    if (!s->buffer && !(s->buffer = blur_buffer_create(w, h)))
        return;
    struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(livia.renderer, s->buffer, NULL);
    if (!pass)
        return;
    wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
        .box = {.width = w, .height = h},
        .color = {0, 0, 0, 0},
        .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
    });
    struct draw_walk d = {.pass = pass, .x = tx + s->extent.x, .y = ty + s->extent.y, .scale = scale};
    wlr_scene_node_for_each_buffer(&s->window->tree->node, draw_buffer, &d);
    if (!wlr_render_pass_submit(pass))
        return;
    wlr_scene_buffer_set_buffer_with_damage(s->node, s->buffer, NULL);
}

/* The grid */

static void layout_grid(void)
{
    struct wlr_box area = o.output->usable;
    size_t n = o.count;
    if (!n)
        return;
    /* The columns that leave the windows largest. */
    size_t best_cols = 1;
    double best = 0;
    for (size_t cols = 1; cols <= n; ++cols) {
        size_t rows = (n + cols - 1) / cols;
        double cw = (area.width - GAP * (double)(cols + 1)) / (double)cols;
        double ch = (area.height - GAP * (double)(rows + 1)) / (double)rows;
        double size = 0;
        for (size_t i = 0; i < n; ++i) {
            const struct wlr_box *b = &o.shown[i].extent;
            double k = fmin(fmin(cw / b->width, ch / b->height), 1.0);
            size += k * k * b->width * b->height;
        }
        if (size > best) {
            best = size;
            best_cols = cols;
        }
    }
    size_t cols = best_cols, rows = (n + cols - 1) / cols;
    double cw = (area.width - GAP * (double)(cols + 1)) / (double)cols;
    double ch = (area.height - GAP * (double)(rows + 1)) / (double)rows;
    for (size_t i = 0; i < n; ++i) {
        size_t row = i / cols, col = i % cols;
        size_t in_row = row == rows - 1 ? n - row * cols : cols;
        /* The last row centred. */
        double left = area.x + (area.width - (in_row * cw + (in_row - 1) * GAP)) / 2.0;
        double cx = left + col * (cw + GAP) + cw / 2.0;
        double cy = area.y + GAP + row * (ch + GAP) + ch / 2.0;
        const struct wlr_box *b = &o.shown[i].extent;
        double k = fmin(fmin(cw / b->width, ch / b->height), 1.0);
        o.shown[i].to = (struct wlr_box){(int)lround(cx - b->width * k / 2), (int)lround(cy - b->height * k / 2),
                                         (int)lround(b->width * k), (int)lround(b->height * k)};
    }
}

static double ease(double t)
{
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return 1 - pow(1 - t, 3); /* Out, cubic. */
}

static struct wlr_box lerp(struct wlr_box a, struct wlr_box b, double t)
{
    return (struct wlr_box){(int)lround(a.x + (b.x - a.x) * t), (int)lround(a.y + (b.y - a.y) * t),
                            (int)lround(a.width + (b.width - a.width) * t),
                            (int)lround(a.height + (b.height - a.height) * t)};
}

static void place_ring(void)
{
    if (o.picked < 0 || (size_t)o.picked >= o.count || o.closing) {
        wlr_scene_node_set_enabled(&o.ring->node, false);
        return;
    }
    struct wlr_box b = o.shown[o.picked].to;
    wlr_scene_node_set_position(&o.ring->node, b.x - 4, b.y - 4);
    wlr_scene_rect_set_size(o.ring, b.width + 8, b.height + 8);
    wlr_scene_node_set_enabled(&o.ring->node, true);
}

/* Opening and closing */

static void shown_free(struct shown *s)
{
    wl_list_remove(&s->destroy.link);
    if (s->node)
        wlr_scene_node_destroy(&s->node->node);
    if (s->buffer)
        wlr_buffer_drop(s->buffer);
}

static void finish(void)
{
    for (size_t i = 0; i < o.count; ++i)
        shown_free(&o.shown[i]);
    free(o.shown);
    o.shown = NULL;
    o.count = 0;
    if (o.tree)
        wlr_scene_node_destroy(&o.tree->node);
    o.tree = NULL;
    o.open = o.closing = false;
    o.picked = -1;
    struct window *chosen = o.chosen;
    o.chosen = NULL;
    if (chosen)
        window_focus(chosen);
    input_pointer_focus(0);
}

/* A window going while it's shown: out of the overview. */
static void shown_destroyed(struct wl_listener *listener, void *data)
{
    (void)data;
    struct shown *s = wl_container_of(listener, s, destroy);
    size_t i = (size_t)(s - o.shown);
    if (o.chosen == s->window)
        o.chosen = NULL;
    shown_free(s);
    memmove(&o.shown[i], &o.shown[i + 1], sizeof *o.shown * (o.count - i - 1));
    --o.count;
    /* The listeners moved with their structs: listen again. */
    for (size_t k = i; k < o.count; ++k) {
        wl_list_remove(&o.shown[k].destroy.link);
        o.shown[k].destroy.notify = shown_destroyed;
        wl_signal_add(&o.shown[k].window->tree->node.events.destroy, &o.shown[k].destroy);
    }
    if (o.picked >= (int)o.count)
        o.picked = (int)o.count - 1;
    if (!o.count) {
        finish();
        return;
    }
    layout_grid();
    place_ring();
    wlr_output_schedule_frame(o.output->wlr_output);
}

void overview_close(struct window *chosen)
{
    if (!o.open || o.closing)
        return;
    o.closing = true;
    o.chosen = chosen;
    o.start = now();
    place_ring();
    wlr_output_schedule_frame(o.output->wlr_output);
}

void overview_toggle(void)
{
    if (o.open) {
        overview_close(NULL);
        return;
    }
    struct wlr_output *wlr_output = output_at(livia.cursor->x, livia.cursor->y);
    struct output *output = wlr_output ? wlr_output->data : NULL;
    if (!output)
        return;
    size_t n = 0;
    struct window *w;
    wl_list_for_each(w, &livia.windows, link) {
        if (w->mapped && !w->minimized && w->tree->node.enabled)
            ++n;
    }
    if (!n)
        return;
    o.shown = calloc(n, sizeof *o.shown);
    o.tree = wlr_scene_tree_create(livia.layers[LAYER_ON_TOP]);
    if (!o.shown || !o.tree) {
        free(o.shown);
        o.shown = NULL;
        if (o.tree)
            wlr_scene_node_destroy(&o.tree->node);
        o.tree = NULL;
        return;
    }
    wlr_scene_node_raise_to_top(&o.tree->node);
    o.output = output;
    struct wlr_box full;
    wlr_output_layout_get_box(livia.layout, wlr_output, &full);
    o.backdrop = wlr_scene_rect_create(o.tree, full.width, full.height, (float[4]){0.04f, 0.04f, 0.05f, 0.0f});
    wlr_scene_node_set_position(&o.backdrop->node, full.x, full.y);
    o.ring = wlr_scene_rect_create(o.tree, 0, 0, (float[4]){0.55f, 0.7f, 1.0f, 1.0f});
    wlr_scene_node_set_enabled(&o.ring->node, false);
    /* The most recently used first: the order they're in. */
    o.count = 0;
    wl_list_for_each(w, &livia.windows, link) {
        if (!w->mapped || w->minimized || !w->tree->node.enabled)
            continue;
        struct shown *s = &o.shown[o.count];
        s->window = w;
        s->node = wlr_scene_buffer_create(o.tree, NULL);
        s->destroy.notify = shown_destroyed;
        wl_signal_add(&w->tree->node.events.destroy, &s->destroy); /* The window's going. */
        ++o.count;
        shown_draw(s);
        int tx = 0, ty = 0;
        wlr_scene_node_coords(&w->tree->node, &tx, &ty);
        s->from = (struct wlr_box){tx + s->extent.x, ty + s->extent.y, s->extent.width, s->extent.height};
        if (s->extent.width <= 0)
            s->extent = (struct wlr_box){0, 0, 1, 1};
    }
    layout_grid();
    o.open = true;
    o.closing = false;
    o.picked = o.count > 1 ? 1 : 0; /* As Alt + Tab: the one before. */
    o.start = now();
    place_ring();
    wlr_seat_pointer_clear_focus(livia.seat);
    wlr_output_schedule_frame(output->wlr_output);
}

/* Each frame of the overview's output: the windows drawn again when
   something changed, and where the zoom has them. */
void overview_frame(struct output *output)
{
    if (!o.open || output != o.output)
        return;
    double t = ease((now() - o.start) / DURATION);
    double k = o.closing ? 1 - t : t;
    if (wlr_scene_output_needs_frame(output->scene_output)) {
        for (size_t i = 0; i < o.count; ++i)
            shown_draw(&o.shown[i]);
    }
    for (size_t i = 0; i < o.count; ++i) {
        struct shown *s = &o.shown[i];
        struct wlr_box b = lerp(s->from, s->to, k);
        wlr_scene_node_set_position(&s->node->node, b.x, b.y);
        wlr_scene_buffer_set_dest_size(s->node, b.width > 0 ? b.width : 1, b.height > 0 ? b.height : 1);
    }
    wlr_scene_rect_set_color(o.backdrop, (float[4]){0.04f * (float)k, 0.04f * (float)k, 0.05f * (float)k,
                                                    0.96f * (float)k});
    if (t < 1) {
        wlr_output_schedule_frame(output->wlr_output);
    } else if (o.closing) {
        finish();
    }
}

/* Input, while it's open */

static int shown_at(double x, double y)
{
    for (size_t i = 0; i < o.count; ++i) {
        if (wlr_box_contains_point(&o.shown[i].to, x, y))
            return (int)i;
    }
    return -1;
}

bool overview_motion(double x, double y)
{
    if (!o.open)
        return false;
    int at = shown_at(x, y);
    if (at >= 0 && at != o.picked) {
        o.picked = at;
        place_ring();
    }
    return true;
}

bool overview_click(double x, double y)
{
    if (!o.open)
        return false;
    if (!o.closing) {
        int at = shown_at(x, y);
        overview_close(at >= 0 ? o.shown[at].window : NULL);
    }
    return true;
}

bool overview_key(xkb_keysym_t sym)
{
    if (!o.open)
        return false;
    if (o.closing)
        return true;
    int n = (int)o.count;
    switch (sym) {
    case XKB_KEY_Escape: overview_close(NULL); return true;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
    case XKB_KEY_space: overview_close(o.picked >= 0 ? o.shown[o.picked].window : NULL); return true;
    case XKB_KEY_Right:
    case XKB_KEY_Down:
    case XKB_KEY_Tab: o.picked = (o.picked + 1) % n; break;
    case XKB_KEY_Left:
    case XKB_KEY_Up:
    case XKB_KEY_ISO_Left_Tab: o.picked = (o.picked - 1 + n) % n; break;
    default: return true; /* Nothing reaches the windows while it's open. */
    }
    place_ring();
    return true;
}
