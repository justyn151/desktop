#ifndef PAGE_H
#define PAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <mupdf/fitz.h>

#include "desk.h"
#include "cursor-shape-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define PAGE_VERSION "0.1.0"

/* Exit statuses. */
enum {
    EXIT_CLOSED = 0,
    EXIT_FAILED = 1,
    EXIT_USAGE = 2,
};

/* Where the page sits in the window, in buffer pixels, for one window size. */
struct geometry {
    double zoom;       /* Buffer pixels per PDF point. */
    fz_irect box;      /* The page at that zoom, as MuPDF rounds it. */
    int width, height; /* Of box. */
    int gap;           /* Background around the page. */
    int content;       /* height plus a gap above and below. */
    int scroll_max;    /* How far the page scrolls; 0 when it fits. */
};

struct reader {
    fz_context *context;
    fz_document *document;
    unsigned char *stdin_data; /* Backs the document when it came from stdin. */
    const char *path;          /* As given; "-" is stdin. */
    int page_count;

    /* The page on screen. page is NULL when it failed to load; then error
       says why. A page that loads but fails to render keeps page and has
       an error too. */
    int index;
    fz_page *page;
    fz_rect bounds; /* In points, as fz_bound_page gives it. */
    char error[256];

    /* The page rendered for the current window, white and opaque, BGRA in
       memory (XRGB8888 on little-endian). */
    fz_pixmap *pixmap;
    int pixmap_index;
    double pixmap_zoom;
    bool render_failed; /* For pixmap_index at pixmap_zoom: don't retry every frame. */

    /* How far down the page is scrolled, 0 at its top and 1 at its bottom,
       so a resize keeps the place. */
    double position;
    double overscroll; /* Touchpad scrolling past an edge, in logical pixels. */

    struct wl_display *display;
    struct wl_registry *registry;
    DeskGlobals globals;
    struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
    struct wl_seat *seat;
    struct wl_keyboard *wl_keyboard;
    struct wl_pointer *pointer;
    struct wp_cursor_shape_device_v1 *cursor_shape;

    DeskWindow window;
    bool running;

    DeskKeyboard keyboard;
    DeskRepeat repeat;

    uint32_t pointer_serial;
    double axis_value;     /* Continuous vertical scroll this frame, logical pixels. */
    int32_t axis_value120; /* Wheel scroll this frame, 120 per notch. */
    bool axis_wheel;       /* axis_value120 arrived this frame. */
};

#endif
