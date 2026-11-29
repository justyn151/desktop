#ifndef PAGE_H
#define PAGE_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include "desk.h"
#include "cursor-shape-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "primary-selection-unstable-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define PAGE_VERSION "0.6.0"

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
/* Pages of text the main thread keeps, for selecting. */
#define TEXT_SLOTS 32

/* A link on a page. */
struct link {
    fz_rect rect; /* On the page, in points. */
    char *uri;    /* Outside the document; NULL for a link inside it. */
    bool file;    /* uri is a path relative to the document, as markdown links to files are. */
    int page;     /* Where a link inside goes; -1 when it can't be resolved. */
    float x, y;   /* The place on that page in points; NAN when unsaid. */
};

struct page_info {
    fz_rect bounds; /* In points, as fz_bound_page gives it. */
    char *error;    /* Why the page can't be shown; NULL when it can. */
    char *label;    /* The printed label (iv, A-3) when it isn't the number; else NULL. */
    struct link *links; /* Known once the worker first renders the page. */
    int link_count;
    bool links_known;
};

/* A search match: count quads from first in the reader's quads. */
struct match {
    int page;
    int first, count;
};

enum ask {
    ASK_NONE,
    ASK_PAGE, /* The go-to-page field. */
    ASK_FIND, /* The search field. */
    ASK_PASSWORD, /* A locked document's password. */
};

/* An outline entry, flattened: entries follow in reading order, each after
   its parent. */
struct entry {
    char *title;
    int depth;
    int parent;    /* -1 at the top. */
    int page;      /* -1 when it goes nowhere. */
    float x, y;    /* In points; NAN when unsaid. */
    bool children; /* Followed by deeper entries. */
    bool open;     /* Its children show. */
    bool visible;  /* Every parent is open. */
};

enum job_kind {
    JOB_TILE, /* Render a piece of a page. */
    JOB_TEXT, /* Extract a page's text. */
};

/* A piece of a page to render: rect is in the page's pixel space at zoom,
   inside fz_round_rect of its bounds scaled by zoom. A text job has only
   the page. */
struct job {
    enum job_kind kind;
    int page;
    double zoom; /* Buffer pixels per point. */
    fz_irect rect;
};

struct result {
    struct job job;
    uint32_t *pixels; /* XRGB8888, rows packed; NULL when it failed. */
    char *error;      /* Why it failed. */
    bool has_links;   /* The page's links, sent once per page. */
    struct link *links;
    int link_count;
    fz_stext_page *text; /* A text job's. */

    /* A page searched (page -1: the search ended), for search generation. */
    uint64_t search;
    fz_quad *quads;       /* The matches, a quad per line of each. */
    unsigned char *starts; /* Whether each quad starts a match. */
    int quad_count;

    /* Copied text, for the clipboard or the primary selection. */
    char *copied;
    bool clipboard;
    uint32_t serial;
};

/* A point of the document, in a page's points. */
struct spot {
    int page;
    fz_point point;
};

/* Text to copy: from a to b in reading order, a not after b. */
struct copy {
    struct spot a, b;
    bool clipboard; /* Else the primary selection. */
    uint32_t serial;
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
    /* The search, run a page at a time when nothing else waits. */
    char *needle;       /* NULL when none. */
    uint64_t search;    /* Its generation. */
    int search_next, search_left;
    struct copy copies[2]; /* Waiting: the clipboard's and the primary's. */
    bool copy_waiting[2];

    /* The thread's own. */
    fz_context *context; /* Cloned from the main one. */
    fz_document *document;
    int page_count;
    bool *links_sent; /* By page. */
    struct slot {
        int page; /* -1 when free. */
        fz_display_list *list;
        struct link *links; /* Until sent with a result. */
        int link_count;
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
    FIT_READING, /* The width, but no more than 100%: for laid-out documents. */
    FIT_NONE,    /* zoom as set. */
};

/* How a document has its pages. */
enum kind {
    KIND_FIXED, /* Pages of its own: PDF. */
    KIND_PAGED, /* Laid out by MuPDF into pages: EPUB, DOCX, ODT. */
    KIND_SHEET, /* Laid out as one continuous sheet: markdown. */
};

/* A point of the document: a page and where in it, as a fraction of its
   size, and the window point it should be at, in buffer pixels. */
struct anchor {
    int file; /* Into reader.files. */
    int page;
    double fx, fy;
    double x, y;
};

/* Places to go back and forward to. */
#define HISTORY 64

/* A file shown in the window, for going back to it: the current one, or
   one a link left. */
struct visited {
    char *path;     /* As given or linked. */
    char *real;     /* realpath, to know it again; NULL for stdin. */
    char *password; /* While it isn't the current one. */
    bool seen;      /* fit and zoom are its own. */
    enum fit fit;
    double zoom;
};

/* page.conf, after the built-in defaults. */
enum dark_start { DARK_OFF, DARK_ON, DARK_FOLLOW };
struct config {
    enum fit fit;        /* [view] zoom, for documents with pages of their own. */
    double zoom;         /* With FIT_NONE: logical pixels per point. */
    int gap;             /* [view] page_gap, logical pixels. */
    enum dark_start dark;
    bool palette;        /* [colors] source = palette. */
    bool background_set; /* [colors] background = #RRGGBB, not auto. */
    uint32_t background;
    bool outline;        /* [outline] show */
    double outline_width;
    bool remember;       /* [places] remember */
    size_t cache_bytes;  /* [render] cache_mb */
};

/* The interface's colors, 0xRRGGBB: page's greys, or from the palette. */
struct colors {
    uint32_t background; /* Around the pages. */
    uint32_t panel, field, text, muted, wrong;
    uint32_t sidebar, hover, section, divider, selection;
    uint32_t paper, ink; /* Dark reading's white and black. */
};

/* Where a file was left, from $XDG_STATE_HOME/page/places. */
struct left {
    char *path;          /* Real path. */
    int64_t size, mtime; /* The file's then, to tell whether it changed. */
    int page;
    double fx, fy;
    enum fit fit;
    double zoom;
    int64_t used;        /* Seconds since the epoch; the newest are kept. */
    bool touched;        /* Changed by this window, to be written. */
};

struct reader {
    fz_context *context;
    pthread_mutex_t mutexes[FZ_LOCK_MAX];
    fz_locks_context locks;
    fz_document *document;
    unsigned char *stdin_data; /* Backs the document when it came from stdin or mark. */
    const char *path;          /* As given; "-" is stdin. files[file].path. */
    struct visited *files;
    int file, file_count;
    size_t file_capacity;
    char *directory;           /* The document's, for links to files; NULL for stdin. */
    enum kind kind;
    bool locked;               /* Waiting for its password; nothing else is set up. */
    char *password;            /* The one that opened it, for reloads. */
    long open_at;              /* -p, counting from 1. */

    /* Reloading when the file changes. */
    DeskWatch watch;
    int64_t reload_at; /* Monotonic milliseconds; 0 for none due. */

    struct config config;
    char config_warning[256]; /* The config's first problem, shown once the window opens. */
    struct colors colors;
    char *palette_path;
    DeskWatch palette_watch;
    bool has_palette;
    DeskPalette palette;

    /* Remembered places, and where the first layout puts the view. */
    struct left *places;
    size_t place_count, place_capacity;
    bool page_given;     /* -p: it wins over the remembered place. */
    bool start_exact;    /* start_anchor, not start_page's top. */
    struct anchor start_anchor;

    /* Dark reading: pages tinted from paper (white) to ink (black). */
    bool dark;
    uint32_t paper, ink; /* 0xRRGGBB */
    uint8_t tint[3][256]; /* Red, green, blue. */
    int page_count;
    struct page_info *pages;
    double reference_width, reference_height; /* The most common page size, for fitting. */

    struct worker worker;

    struct entry *outline;
    int outline_count;
    size_t outline_capacity;
    int *rows; /* The visible entries, in order. */
    int row_count;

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

    /* The outline sidebar, on the left. */
    bool sidebar;
    double sidebar_width;  /* Logical pixels. */
    double sidebar_scroll; /* Buffer pixels. */
    int section;           /* The row of the section being read; -1 for none. */
    int hover_row;         /* -1 for none. */
    bool resizing;         /* Dragging its edge. */

    /* Jumps to go back and forward across, oldest first. */
    struct anchor back[HISTORY], forward[HISTORY];
    int back_count, forward_count;

    /* The field at the top: go to page, or find. */
    enum ask asking;
    DeskText field;
    bool field_error; /* What was entered names no page. */

    /* The search: matches in page order, as the worker finds them. */
    char *needle;      /* NULL when there's no search. */
    uint64_t search;   /* Its generation; results of others are dropped. */
    struct match *matches;
    size_t match_count, match_capacity;
    fz_quad *quads;
    size_t quad_count, quad_capacity;
    int match;         /* The current one, -1 for none yet. */
    bool search_done;
    int searched;      /* Pages searched. */
    struct spot search_from; /* The view's top when it started: the first match is after it. */
    bool search_remembered;  /* Back returns to before this field's first jump. */
    bool search_quiet;       /* Found matches don't move the view: a reload's search. */

    /* Pages of text, for the selection. */
    struct {
        int page; /* -1 when free. */
        fz_stext_page *text;
        uint64_t used;
    } texts[TEXT_SLOTS];

    /* The selection, from anchor to end, in either order. */
    bool selected;
    struct spot anchor, end;
    int snap;          /* FZ_SELECT_CHARS, _WORDS or _LINES. */
    bool selecting;    /* The left button is down over the pages. */
    bool moved;        /* It has moved since the press: a drag, not a click. */
    double press_x, press_y; /* Logical. */
    uint32_t click_time;
    int clicks;        /* 1, 2 or 3 in a row. */
    uint32_t button_serial, key_serial;
    DeskClipboard clipboard;

    /* Links under the pointer and under a press, -1 for none. */
    int hover_page, hover_link;
    int press_page, press_link;

    /* A note in the bottom-left corner, faded out like the counter. */
    char message[512];
    int64_t message_since;

    struct wl_display *display;
    struct wl_registry *registry;
    DeskGlobals globals;
    struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
    struct wl_seat *seat;
    struct wl_keyboard *wl_keyboard;
    struct wl_pointer *pointer;
    struct wp_cursor_shape_device_v1 *cursor_shape;
    int cursor; /* The shape set, -1 after the pointer enters. */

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
