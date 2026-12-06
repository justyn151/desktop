/* Title bars. An app that asks for server-side decorations through
   xdg-decoration (or asks nothing once it has the protocol's object) gets
   one; one that asks for client-side, or never speaks the protocol (GTK),
   draws its own. The bar is a buffer of its own in the window's tree, drawn
   again only when the title, width, scale, focus, maximize, the hovered
   button or wall's palette changes. An invisible margin around the frame
   resizes it. */
#define _GNU_SOURCE
#include "livia.h"

#include <drm_fourcc.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>

#define MARGIN 6 /* Around the frame, for resizing. */
#define CORNER 20 /* This near a corner along an edge, both edges. */
#define DOUBLE_CLICK_MS 400

#define LISTEN(signal, listener, handler) ((listener)->notify = (handler), wl_signal_add((signal), (listener)))

/* A dark palette for when wall hasn't written one. */
static DeskPalette palette = {{
    [DESK_BACKGROUND] = 0x1b1e26, [DESK_FOREGROUND] = 0xdfe2eb, [DESK_ACCENT] = 0x9ecaff,
    [DESK_HIGHLIGHT] = 0xbbc7db, [DESK_MUTED] = 0x8c9199, [DESK_SELECTION_BACKGROUND] = 0x3a4857,
    [DESK_SELECTION_FOREGROUND] = 0xdfe2eb, [DESK_BORDER_ACTIVE] = 0x9ecaff, [DESK_BORDER_INACTIVE] = 0x42474e,
    [DESK_URGENT] = 0xffb4ab,
}};
static char *palette_path;
static DeskWatch watch = {.fd = -1};
static int watch_fd = -1;
static struct wl_event_source *watch_source;

/* Pixels the scene can show: a wlr_buffer over memory of our own. */

struct pixels {
    struct wlr_buffer base;
    uint32_t *data;
};

static void pixels_destroy(struct wlr_buffer *buffer)
{
    struct pixels *pixels = wl_container_of(buffer, pixels, base);
    wlr_buffer_finish(buffer);
    free(pixels->data);
    free(pixels);
}

static bool pixels_begin(struct wlr_buffer *buffer, uint32_t flags, void **data, uint32_t *format, size_t *stride)
{
    struct pixels *pixels = wl_container_of(buffer, pixels, base);
    if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE)
        return false;
    *data = pixels->data;
    *format = DRM_FORMAT_ARGB8888;
    *stride = (size_t)buffer->width * 4;
    return true;
}

static void pixels_end(struct wlr_buffer *buffer)
{
}

static const struct wlr_buffer_impl pixels_impl = {
    .destroy = pixels_destroy,
    .begin_data_ptr_access = pixels_begin,
    .end_data_ptr_access = pixels_end,
};

static struct pixels *pixels_create(int width, int height)
{
    struct pixels *pixels = calloc(1, sizeof *pixels);
    if (!pixels || !(pixels->data = calloc((size_t)width * height, 4))) {
        free(pixels);
        return NULL;
    }
    wlr_buffer_init(&pixels->base, &pixels_impl, width, height);
    return pixels;
}

/* The bar */

static float window_scale(struct window *window)
{
    struct wlr_box frame = window_target(window);
    struct wlr_output *output = output_at(frame.x + frame.width / 2.0, frame.y + frame.height / 2.0);
    return output ? output->scale : 1;
}

static void redraw(struct window *window, int width, float scale)
{
    int pixel_width = (int)ceilf(width * scale), pixel_height = (int)ceilf(TITLE_HEIGHT * scale);
    struct pixels *pixels = pixel_width > 0 ? pixels_create(pixel_width, pixel_height) : NULL;
    if (!pixels) {
        wlr_scene_buffer_set_buffer(window->title, NULL);
        return;
    }
    const char *title = window_title(window);
    struct title_look look = {
        .text = title && *title ? title : window_app_id(window),
        .focused = window_focused() == window,
        .maximized = window->maximized,
        .hover = window->hover,
        .palette = &palette,
    };
    title_draw(pixels->data, pixel_width, pixel_height, scale, &look);
    wlr_scene_buffer_set_buffer(window->title, &pixels->base);
    wlr_buffer_drop(&pixels->base);
    window->drawn.width = width, window->drawn.scale = scale;
    window->drawn.focused = look.focused, window->drawn.maximized = look.maximized, window->drawn.hover = look.hover;
    window->drawn.stale = false;
}

/* The bar and the margin to the window's frame now; drawn again if
   anything it shows changed. */
/* Tiled, a border all round in the palette's colours: border_active
   focused, border_inactive otherwise. Four rects around the frame. */
static void border_update(struct window *window)
{
    int width = window_border(window);
    if (!width) {
        for (int i = 0; i < 4; ++i)
            if (window->border[i])
                wlr_scene_node_set_enabled(&window->border[i]->node, false);
        return;
    }
    uint32_t rgb = palette.rgb[window_focused() == window ? DESK_BORDER_ACTIVE : DESK_BORDER_INACTIVE];
    const float color[4] = {((rgb >> 16) & 0xff) / 255.0f, ((rgb >> 8) & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1};
    struct wlr_box frame = window_target(window);
    const struct wlr_box sides[4] = {
        {0, 0, frame.width, width},
        {0, frame.height - width, frame.width, width},
        {0, width, width, frame.height - 2 * width},
        {frame.width - width, width, width, frame.height - 2 * width},
    };
    for (int i = 0; i < 4; ++i) {
        if (!window->border[i] && !(window->border[i] = wlr_scene_rect_create(window->tree, 0, 0, color)))
            return;
        struct wlr_scene_rect *rect = window->border[i];
        wlr_scene_rect_set_color(rect, color);
        wlr_scene_rect_set_size(rect, sides[i].width > 0 ? sides[i].width : 0, sides[i].height > 0 ? sides[i].height : 0);
        wlr_scene_node_set_position(&rect->node, sides[i].x, sides[i].y);
        wlr_scene_node_set_enabled(&rect->node, true);
    }
}

void decoration_update(struct window *window)
{
    if (!window->mapped)
        return;
    border_update(window);
    if (!window_title_height(window)) {
        if (window->title)
            wlr_scene_node_set_enabled(&window->title->node, false);
        if (window->margin)
            wlr_scene_node_set_enabled(&window->margin->node, false);
        return;
    }
    if (!window->title) {
        static const float clear[4] = {0, 0, 0, 0};
        window->margin = wlr_scene_rect_create(window->tree, 0, 0, clear);
        window->title = wlr_scene_buffer_create(window->tree, NULL);
        if (!window->margin || !window->title)
            return;
        wlr_scene_node_lower_to_bottom(&window->margin->node);
        window->drawn.stale = true;
    }
    struct wlr_box frame = window_target(window);
    /* Maximized, nothing resizes it from the edges. */
    wlr_scene_node_set_enabled(&window->margin->node, !window->maximized);
    wlr_scene_rect_set_size(window->margin, frame.width + 2 * MARGIN, frame.height + 2 * MARGIN);
    wlr_scene_node_set_position(&window->margin->node, -MARGIN, -MARGIN);
    wlr_scene_node_set_enabled(&window->title->node, true);
    wlr_scene_buffer_set_dest_size(window->title, frame.width, TITLE_HEIGHT);
    float scale = window_scale(window);
    if (window->drawn.stale || window->drawn.width != frame.width || window->drawn.scale != scale ||
        window->drawn.focused != (window_focused() == window) || window->drawn.maximized != window->maximized ||
        window->drawn.hover != window->hover)
        redraw(window, frame.width, scale);
}

/* What part of the frame a scene node at sx, sy (its own coordinates) is. */
enum part decoration_hit(struct window *window, struct wlr_scene_node *node, double sx, double sy, uint32_t *edges)
{
    *edges = 0;
    if (window->title && node == &window->title->node)
        return title_part(window_target(window).width, sx);
    if (!window->margin || node != &window->margin->node)
        return PART_NONE;
    struct wlr_box frame = window_target(window);
    double x = sx - MARGIN, y = sy - MARGIN;
    uint32_t e = (x < 0 ? WLR_EDGE_LEFT : x >= frame.width ? WLR_EDGE_RIGHT : 0) |
                 (y < 0 ? WLR_EDGE_TOP : y >= frame.height ? WLR_EDGE_BOTTOM : 0);
    if (e & (WLR_EDGE_LEFT | WLR_EDGE_RIGHT))
        e |= y < CORNER ? WLR_EDGE_TOP : y >= frame.height - CORNER ? WLR_EDGE_BOTTOM : 0;
    if (e & (WLR_EDGE_TOP | WLR_EDGE_BOTTOM))
        e |= x < CORNER ? WLR_EDGE_LEFT : x >= frame.width - CORNER ? WLR_EDGE_RIGHT : 0;
    *edges = e;
    return e ? PART_EDGE : PART_NONE;
}

/* The button under the pointer lit, and the last one dark again. */
void decoration_hover(struct window *window, enum part part)
{
    if (part != PART_MINIMIZE && part != PART_MAXIMIZE && part != PART_CLOSE)
        window = NULL, part = PART_NONE;
    if (livia.hover == window && (!window || window->hover == part))
        return;
    if (livia.hover) {
        livia.hover->hover = PART_NONE;
        decoration_update(livia.hover);
    }
    livia.hover = window;
    if (window) {
        window->hover = part;
        decoration_update(window);
    }
}

/* Clicks */

void decoration_press(const struct hit *hit, uint32_t time)
{
    struct window *window = hit->window;
    switch (hit->part) {
    case PART_TITLE:
        if (livia.title_click.window == window && time - livia.title_click.time < DOUBLE_CLICK_MS) {
            livia.title_click.window = NULL;
            window_set_maximized(window, !window->maximized);
            return;
        }
        livia.title_click.window = window, livia.title_click.time = time;
        input_grab(window, GRAB_MOVE, 0, true);
        return;
    case PART_EDGE:
        input_grab(window, GRAB_RESIZE, hit->edges, true);
        return;
    case PART_MINIMIZE:
    case PART_MAXIMIZE:
    case PART_CLOSE:
        livia.press.window = window, livia.press.part = hit->part;
        return;
    default:
        return;
    }
}

/* A button acts when released over itself. True when the release was a
   title bar's. */
bool decoration_release(const struct hit *hit)
{
    struct window *window = livia.press.window;
    enum part part = livia.press.part;
    if (!window)
        return false;
    livia.press.window = NULL;
    if (hit->window != window || hit->part != part)
        return true;
    switch (part) {
    case PART_MINIMIZE: window_set_minimized(window, true); break;
    case PART_MAXIMIZE: window_set_maximized(window, !window->maximized); break;
    case PART_CLOSE: window_close(window); break;
    default: break;
    }
    return true;
}

/* xdg-decoration */

/* Its mode, once the surface can be configured: what it asked for, or a
   title bar when it asked for nothing. */
void decoration_configure(struct window *window)
{
    if (!window->decoration || !window->toplevel || !window->toplevel->base->initialized)
        return;
    /* A rule's title_bar = false: the app draws its own, or has none. */
    enum wlr_xdg_toplevel_decoration_v1_mode mode =
        window->no_title_bar || window->decoration->requested_mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
            ? WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
            : WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
    wlr_xdg_toplevel_decoration_v1_set_mode(window->decoration, mode);
    bool decorated = mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
    if (decorated != window->decorated) {
        window->decorated = decorated;
        window_arrange(window);
    }
}

static void decoration_request_mode(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, decoration_request_mode);
    decoration_configure(window);
}

static void decoration_destroy(struct wl_listener *listener, void *data)
{
    struct window *window = wl_container_of(listener, window, decoration_destroy);
    decoration_forget(window);
    if (window->decorated) {
        window->decorated = false;
        window_arrange(window);
    }
}

/* The window lets go of its decoration object. */
void decoration_forget(struct window *window)
{
    if (!window->decoration)
        return;
    wl_list_remove(&window->decoration_request_mode.link);
    wl_list_remove(&window->decoration_destroy.link);
    window->decoration = NULL;
}

void decoration_new(struct wl_listener *listener, void *data)
{
    struct wlr_xdg_toplevel_decoration_v1 *decoration = data;
    struct window *window = window_from_toplevel(decoration->toplevel);
    if (!window || window->decoration)
        return;
    window->decoration = decoration;
    LISTEN(&decoration->events.request_mode, &window->decoration_request_mode, decoration_request_mode);
    LISTEN(&decoration->events.destroy, &window->decoration_destroy, decoration_destroy);
    decoration_configure(window);
}

/* wall's palette, read again when it changes */

static void palette_load(void)
{
    DeskPalette next;
    if (!palette_path || desk_palette_load(palette_path, &next))
        return; /* The last one stays. */
    if (!memcmp(&next, &palette, sizeof next))
        return;
    palette = next;
    struct window *window;
    wl_list_for_each(window, &livia.windows, link) {
        window->drawn.stale = true;
        decoration_update(window);
    }
}

static int watch_ready(int fd, uint32_t mask, void *data);

static void watch_register(void)
{
    if (watch_source && watch_fd == watch.fd)
        return;
    if (watch_source)
        wl_event_source_remove(watch_source);
    watch_source = NULL;
    watch_fd = watch.fd;
    if (watch.fd >= 0)
        watch_source = wl_event_loop_add_fd(livia.loop, watch.fd, WL_EVENT_READABLE, watch_ready, NULL);
}

static int watch_ready(int fd, uint32_t mask, void *data)
{
    short revents = (short)((mask & WL_EVENT_READABLE ? POLLIN : 0) | (mask & WL_EVENT_HANGUP ? POLLHUP : 0) |
                            (mask & WL_EVENT_ERROR ? POLLERR : 0));
    if (desk_watch_changed(&watch, revents))
        palette_load();
    watch_register();
    return 0;
}

void decoration_setup(void)
{
    if (!(palette_path = desk_palette_path()))
        return;
    palette_load();
    if (desk_watch_open(&watch, palette_path))
        watch_register();
}

void decoration_finish(void)
{
    if (watch_source)
        wl_event_source_remove(watch_source);
    watch_source = NULL;
    desk_watch_close(&watch);
    free(palette_path);
    palette_path = NULL;
    title_finish();
}
