#ifndef PAGE_H
#define PAGE_H

#include <pthread.h>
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

#define PAGE_VERSION "0.2.0"

/* Exit statuses. */
enum {
    EXIT_CLOSED = 0,
    EXIT_FAILED = 1,
    EXIT_USAGE = 2,
};

/* Rendered pieces of a page are at most TILE × TILE buffer pixels. */
#define TILE 1024
/* Display lists the worker keeps, most recently used. */
#define LIST_SLOTS 16

struct page_info {
    fz_rect bounds; /* In points, as fz_bound_page gives it. */
    char *error;    /* Why the page can't be shown; NULL when it can. */
};

/* A piece of a page to render: rect is in the page's pixel space at zoom,
   inside fz_round_rect of its bounds scaled by zoom. */
struct job {
    int page;
    double zoom; /* Buffer pixels per point. */
    fz_irect rect;
};

struct result {
    struct job job;
    uint32_t *pixels; /* XRGB8888, rows packed; NULL when it failed. */
    char *error;      /* Why it failed. */
};

/* The rendering thread. After it starts, only it uses the document. */
struct worker {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    int event; /* eventfd: results are waiting. */
    bool started;

    /* Shared, under lock. */
    struct job *jobs; /* A stack: the last is next. */
    size_t job_count, job_capacity;
    struct result *results;
    size_t result_count, result_capacity;
    bool busy;          /* Rendering current. */
    struct job current;
    fz_cookie cookie;   /* Its abort stops current early. */
    bool quit;

    /* The thread's own. */
    fz_context *context; /* Cloned from the main one. */
    fz_document *document;
    const struct page_info *pages;
    struct {
        int page; /* -1 when free. */
        fz_display_list *list;
        uint64_t used;
    } lists[LIST_SLOTS];
    uint64_t tick;
};

/* A rendered piece of a page, kept until memory runs short. */
struct tile {
    struct job key;
    uint32_t *pixels;
    uint64_t used; /* The frame that last drew it. */
};

enum fit {
    FIT_WIDTH,
    FIT_PAGE,
    FIT_NONE, /* zoom as set. */
};

/* A point of the document: a page and where in it, as a fraction of its
   size, and the window point it should be at, in buffer pixels. */
struct anchor {
    int page;
    double fx, fy;
    double x, y;
};

struct reader {
    fz_context *context;
    pthread_mutex_t mutexes[FZ_LOCK_MAX];
    fz_locks_context locks;
    fz_document *document;
    unsigned char *stdin_data; /* Backs the document when it came from stdin. */
    const char *path;          /* As given; "-" is stdin. */
    int page_count;
    struct page_info *pages;
    double reference_width, reference_height; /* The most common page size, for fitting. */

    struct worker worker;

    /* What's shown. zoom is logical pixels per point (96/72 is 100%). */
    enum fit fit;
    double zoom;
    int start_page; /* Scrolled to on the first layout; -1 after. */

    /* The layout, for one window size and zoom, in buffer pixels: pages
       stacked with gap between them and around them. */
    bool laid_out;
    int layout_width, layout_height;
    double layout_zoom; /* Buffer pixels per point. */
    fz_irect *boxes;    /* Each page at layout_zoom. */
    int64_t *tops;      /* Where each page starts. */
    int64_t document_height;
    int document_width;
    int gap;
    double scroll_x, scroll_y; /* The window's top-left in the document. */

    struct tile *tiles;
    size_t tile_count, tile_capacity, tile_bytes;
    uint64_t frame;
    struct job *sent; /* The jobs last given to the worker, in order. */
    size_t sent_count, sent_capacity;
    struct job *wanted;
    size_t wanted_count, wanted_capacity;

    /* The page counter shown while moving, then faded out. */
    DeskFont *font;
    double font_scale;
    int64_t counter_since; /* Monotonic milliseconds; 0 for hidden. */
    double shown_scroll_y, shown_zoom;
    int current; /* The page at the window's middle, for the title. */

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

    /* Pointer, in logical surface coordinates. */
    uint32_t pointer_serial;
    bool pointer_inside;
    double pointer_x, pointer_y;
    bool dragging; /* Middle button held. */
    double axis_x, axis_y;       /* Continuous scroll this frame, logical pixels. */
    int32_t axis_x120, axis_y120; /* Wheel scroll this frame, 120 per notch. */
    bool axis_wheel;
};

#endif
