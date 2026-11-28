#define _GNU_SOURCE
#include "page.h"

#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#define MAX_STDIN_BYTES ((size_t)1 << 30)
/* Rendered tiles are dropped, oldest first, past this. Those on screen stay. */
#define TILE_BUDGET ((size_t)256 << 20)
#define MAX_TILES 1024 /* So lookups stay quick when tiny pages fill the cache. */
#define BACKGROUND 0xff1e1e1eu
#define PAGE_WHITE 0xffffffffu  /* A page before its tiles arrive. */
#define FAILED_PAGE 0xff3a3a3au /* A page that can't be shown. */
#define GAP 8                   /* Logical pixels between and around pages. */
#define SCROLL_STEP 64          /* Logical pixels per arrow press. */
#define WHEEL_STEP 80           /* Logical pixels per wheel notch. */
#define SCREEN_OVERLAP 0.1      /* Of the window kept on screen by Space. */
#define ACTUAL_SIZE (96.0 / 72) /* Logical pixels per point at 100%. */
#define MIN_ZOOM 0.1            /* Times ACTUAL_SIZE, unless fitting needs less. */
#define MAX_ZOOM 32.0
#define ZOOM_STEP 1.2599210498948732 /* Three steps double. */
#define SMOOTH_ZOOM 200.0       /* Touchpad scroll, in logical pixels, that doubles or halves the zoom. */
#define MAX_REPEATS 8           /* Repeats handled at once after a stall. */
/* The page counter. */
#define COUNTER_SIZE 13.0       /* Logical pixels. */
#define COUNTER_HOLD 1000       /* Milliseconds shown after the last move. */
#define COUNTER_FADE 300
#define COUNTER_BACKGROUND 0x2a2a2au
#define COUNTER_TEXT 0xe6e6e6u
/* A floating window starts this share of the output tall. */
#define INITIAL_SHARE 0.9
#define FALLBACK_HEIGHT 1000

static int64_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* Make room for need items of size in *array. */
static bool reserve(void **array, size_t *capacity, size_t need, size_t size)
{
    if (need <= *capacity)
        return true;
    size_t grown = *capacity ? *capacity : 16;
    while (grown < need)
        grown *= 2;
    void *bigger = realloc(*array, grown * size);
    if (!bigger)
        return false;
    *array = bigger;
    *capacity = grown;
    return true;
}

/* MuPDF */

/* MuPDF reports errors through fz_try and fz_catch, and page prints them
   itself, so its error callback stays quiet. Warnings (repaired files,
   missing fonts) go to stderr. */
static void quiet_error(void *user, const char *message)
{
    (void)user;
    (void)message;
}

static void print_warning(void *user, const char *message)
{
    (void)user;
    fprintf(stderr, "page: warning: %s\n", message);
}

/* Copy the caught exception's message and mark it handled. */
static void caught(fz_context *context, char *error, size_t size)
{
    snprintf(error, size, "%s", fz_caught_message(context));
    fz_report_error(context);
}

/* The locks MuPDF needs to share its store between the main thread and
   the worker. */
static void lock_mupdf(void *user, int lock)
{
    pthread_mutex_lock(&((pthread_mutex_t *)user)[lock]);
}

static void unlock_mupdf(void *user, int lock)
{
    pthread_mutex_unlock(&((pthread_mutex_t *)user)[lock]);
}

static bool same_job(const struct job *a, const struct job *b)
{
    return a->page == b->page && a->zoom == b->zoom && a->rect.x0 == b->rect.x0 && a->rect.y0 == b->rect.y0 &&
           a->rect.x1 == b->rect.x1 && a->rect.y1 == b->rect.y1;
}

/* Read all of stdin, which MuPDF needs to seek in. */
static unsigned char *read_stdin(size_t *length)
{
    size_t size = 0, capacity = 1 << 16;
    unsigned char *buffer = malloc(capacity);
    if (!buffer)
        return NULL;
    for (;;) {
        if (size == capacity) {
            if (capacity >= MAX_STDIN_BYTES) {
                free(buffer);
                errno = EFBIG;
                return NULL;
            }
            capacity *= 2;
            unsigned char *grown = realloc(buffer, capacity);
            if (!grown) {
                free(buffer);
                return NULL;
            }
            buffer = grown;
        }
        ssize_t got = read(STDIN_FILENO, buffer + size, capacity - size);
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0) {
            free(buffer);
            return NULL;
        }
        if (got == 0)
            break;
        size += (size_t)got;
    }
    if (size == 0) {
        free(buffer);
        errno = 0; /* Reported as an empty input. */
        return NULL;
    }
    *length = size;
    return buffer;
}

/* Each fz_try below sits in a function of its own, so no local changes
   between its setjmp and a longjmp back. */

static bool register_handlers(fz_context *context, char *error, size_t size)
{
    fz_try(context) {
        fz_register_document_handlers(context);
    }
    fz_catch(context) {
        caught(context, error, size);
        return false;
    }
    return true;
}

static fz_document *open_memory(fz_context *context, const unsigned char *data, size_t length, char *error,
                                size_t size)
{
    fz_stream *stream = NULL;
    fz_document *document = NULL;
    fz_var(stream);
    fz_var(document);
    fz_try(context) {
        stream = fz_open_memory(context, data, length);
        /* The content decides the type; this is the fallback. */
        document = fz_open_document_with_stream(context, "application/pdf", stream);
    }
    fz_always(context) {
        fz_drop_stream(context, stream); /* The document keeps its own reference. */
    }
    fz_catch(context) {
        caught(context, error, size);
        return NULL;
    }
    return document;
}

static fz_document *open_path(fz_context *context, const char *path, char *error, size_t size)
{
    fz_document *document = NULL;
    fz_var(document);
    fz_try(context) {
        document = fz_open_document(context, path);
    }
    fz_catch(context) {
        caught(context, error, size);
        return NULL;
    }
    return document;
}

static int count_pages(fz_context *context, fz_document *document, char *error, size_t size)
{
    int count = -1;
    fz_var(count);
    fz_try(context) {
        count = fz_count_pages(context, document);
    }
    fz_catch(context) {
        caught(context, error, size);
        return -1;
    }
    if (count <= 0)
        snprintf(error, size, "the document has no pages");
    return count;
}

static bool bound_page(fz_context *context, fz_document *document, int index, fz_rect *bounds, char *error,
                       size_t size)
{
    fz_page *page = NULL;
    fz_var(page);
    fz_try(context) {
        page = fz_load_page(context, document, index);
        *bounds = fz_bound_page(context, page);
    }
    fz_always(context) {
        fz_drop_page(context, page);
    }
    fz_catch(context) {
        caught(context, error, size);
        return false;
    }
    if (fz_is_empty_rect(*bounds)) {
        snprintf(error, size, "the page has no size");
        return false;
    }
    return true;
}

static int compare_sizes(const void *a, const void *b)
{
    const long *x = a, *y = b;
    return x[0] != y[0] ? (x[0] > y[0]) - (x[0] < y[0]) : (x[1] > y[1]) - (x[1] < y[1]);
}

/* Bound every page (about 3 µs each for a PDF) and pick the most common
   size, which fitting uses so one odd page doesn't set the zoom. A page
   that won't load takes the size of the one before it. */
static bool bound_pages(struct reader *reader, char *error, size_t size)
{
    reader->pages = calloc((size_t)reader->page_count, sizeof *reader->pages);
    long (*sizes)[2] = malloc((size_t)reader->page_count * sizeof *sizes);
    if (!reader->pages || !sizes) {
        free(sizes);
        snprintf(error, size, "out of memory");
        return false;
    }
    fz_rect last = { 0, 0, 595, 842 }; /* A4 */
    for (int i = 0; i < reader->page_count; ++i) {
        char message[256];
        struct page_info *page = &reader->pages[i];
        if (bound_page(reader->context, reader->document, i, &page->bounds, message, sizeof message)) {
            last = page->bounds;
        } else {
            page->bounds = last;
            page->error = strdup(message);
            if (!page->error) {
                free(sizes);
                snprintf(error, size, "out of memory");
                return false;
            }
        }
        sizes[i][0] = lround(page->bounds.x1 - page->bounds.x0);
        sizes[i][1] = lround(page->bounds.y1 - page->bounds.y0);
    }
    qsort(sizes, (size_t)reader->page_count, sizeof *sizes, compare_sizes);
    int best = 0, best_run = 0;
    for (int i = 0, run = 0; i < reader->page_count; ++i) {
        run = i > 0 && compare_sizes(sizes[i], sizes[i - 1]) == 0 ? run + 1 : 1;
        if (run > best_run) {
            best_run = run;
            best = i;
        }
    }
    /* Every page a different size: the first page's. */
    long width = sizes[best][0], height = sizes[best][1];
    if (best_run == 1 && reader->page_count > 1) {
        width = lround(reader->pages[0].bounds.x1 - reader->pages[0].bounds.x0);
        height = lround(reader->pages[0].bounds.y1 - reader->pages[0].bounds.y0);
    }
    reader->reference_width = width > 0 ? width : 1;
    reader->reference_height = height > 0 ? height : 1;
    free(sizes);
    return true;
}

/* Open the document, count its pages and bound them. Return false with a
   message. */
static bool open_document(struct reader *reader, char *error, size_t size)
{
    fz_context *context = reader->context;
    if (!register_handlers(context, error, size))
        return false;
    if (strcmp(reader->path, "-") == 0) {
        if (isatty(STDIN_FILENO)) {
            snprintf(error, size, "refusing to read a document from a terminal");
            return false;
        }
        size_t length;
        reader->stdin_data = read_stdin(&length);
        if (!reader->stdin_data) {
            snprintf(error, size, "%s", errno ? strerror(errno) : "empty input");
            return false;
        }
        reader->document = open_memory(context, reader->stdin_data, length, error, size);
    } else {
        reader->document = open_path(context, reader->path, error, size);
    }
    if (!reader->document)
        return false;
    if (fz_needs_password(context, reader->document) && !fz_authenticate_password(context, reader->document, "")) {
        snprintf(error, size, "the document needs a password, which page doesn't support yet");
        return false;
    }
    reader->page_count = count_pages(context, reader->document, error, size);
    if (reader->page_count <= 0)
        return false;
    return bound_pages(reader, error, size);
}

/* Worker */

/* Record a page's display list: everything on it, ready to be drawn at any
   zoom without parsing the page again. */
static fz_display_list *build_list(fz_context *context, fz_document *document, int index, fz_cookie *cookie,
                                   char *error, size_t size)
{
    fz_page *page = NULL;
    fz_display_list *list = NULL;
    fz_device *device = NULL;
    fz_var(page);
    fz_var(list);
    fz_var(device);
    fz_try(context) {
        page = fz_load_page(context, document, index);
        list = fz_new_display_list(context, fz_bound_page(context, page));
        device = fz_new_list_device(context, list);
        fz_run_page(context, page, device, fz_identity, cookie);
        fz_close_device(context, device);
    }
    fz_always(context) {
        fz_drop_device(context, device);
        fz_drop_page(context, page);
    }
    fz_catch(context) {
        caught(context, error, size);
        fz_drop_display_list(context, list);
        return NULL;
    }
    return list;
}

/* Draw the job's rectangle of a display list into pixels, white below. */
static bool draw_list(fz_context *context, fz_display_list *list, const struct job *job, uint32_t *pixels,
                      fz_cookie *cookie, char *error, size_t size)
{
    fz_pixmap *pixmap = NULL;
    fz_device *device = NULL;
    fz_var(pixmap);
    fz_var(device);
    fz_try(context) {
        /* BGRA bytes are XRGB8888 on little-endian. */
        pixmap = fz_new_pixmap_with_bbox_and_data(context, fz_device_bgr(context), job->rect, NULL, 1,
                                                  (unsigned char *)pixels);
        fz_clear_pixmap_with_value(context, pixmap, 0xff);
        device = fz_new_draw_device(context, fz_identity, pixmap);
        fz_run_display_list(context, list, device, fz_scale((float)job->zoom, (float)job->zoom),
                            fz_rect_from_irect(job->rect), cookie);
        fz_close_device(context, device);
    }
    fz_always(context) {
        fz_drop_device(context, device);
        fz_drop_pixmap(context, pixmap); /* pixels stay ours. */
    }
    fz_catch(context) {
        caught(context, error, size);
        return false;
    }
    return true;
}

static bool aborted(struct worker *worker)
{
    pthread_mutex_lock(&worker->lock);
    bool abort = worker->cookie.abort != 0;
    pthread_mutex_unlock(&worker->lock);
    return abort;
}

/* The page's display list, from the cache or built and cached. NULL with
   error, or with error empty when the job was cancelled. */
static fz_display_list *worker_list(struct worker *worker, int page, char *error, size_t size)
{
    int oldest = 0;
    for (int i = 0; i < LIST_SLOTS; ++i) {
        if (worker->lists[i].page == page) {
            worker->lists[i].used = ++worker->tick;
            return worker->lists[i].list;
        }
        if (worker->lists[i].used < worker->lists[oldest].used)
            oldest = i;
    }
    fz_display_list *list = build_list(worker->context, worker->document, page, &worker->cookie, error, size);
    if (aborted(worker)) {
        fz_drop_display_list(worker->context, list); /* Possibly incomplete. */
        error[0] = 0;
        return NULL;
    }
    if (!list)
        return NULL;
    fz_drop_display_list(worker->context, worker->lists[oldest].list);
    worker->lists[oldest].page = page;
    worker->lists[oldest].list = list;
    worker->lists[oldest].used = ++worker->tick;
    return list;
}

/* Render a job. Return false when it was cancelled. */
static bool worker_run(struct worker *worker, const struct job *job, struct result *result)
{
    char error[256] = "";
    fz_display_list *list = worker_list(worker, job->page, error, sizeof error);
    if (!list) {
        if (!error[0])
            return false;
        result->error = strdup(error);
        return true;
    }
    size_t width = (size_t)(job->rect.x1 - job->rect.x0), height = (size_t)(job->rect.y1 - job->rect.y0);
    uint32_t *pixels = malloc(width * height * sizeof *pixels);
    if (!pixels) {
        result->error = strdup("out of memory");
        return true;
    }
    bool ok = draw_list(worker->context, list, job, pixels, &worker->cookie, error, sizeof error);
    if (aborted(worker)) {
        free(pixels);
        return false;
    }
    if (!ok) {
        free(pixels);
        result->error = strdup(error);
        return true;
    }
    result->pixels = pixels;
    return true;
}

static void *worker_main(void *data)
{
    struct worker *worker = data;
    pthread_mutex_lock(&worker->lock);
    while (!worker->quit) {
        if (!worker->job_count) {
            pthread_cond_wait(&worker->wake, &worker->lock);
            continue;
        }
        struct job job = worker->jobs[--worker->job_count];
        worker->busy = true;
        worker->current = job;
        memset(&worker->cookie, 0, sizeof worker->cookie);
        pthread_mutex_unlock(&worker->lock);

        struct result result = { .job = job };
        bool done = worker_run(worker, &job, &result);

        pthread_mutex_lock(&worker->lock);
        worker->busy = false;
        if (!done || !reserve((void **)&worker->results, &worker->result_capacity, worker->result_count + 1,
                              sizeof *worker->results)) {
            free(result.pixels);
            free(result.error);
            continue;
        }
        worker->results[worker->result_count++] = result;
        uint64_t one = 1;
        (void)!write(worker->event, &one, sizeof one);
    }
    pthread_mutex_unlock(&worker->lock);
    for (int i = 0; i < LIST_SLOTS; ++i)
        fz_drop_display_list(worker->context, worker->lists[i].list);
    return NULL;
}

/* Hand the document to a new thread. The main thread doesn't touch the
   document after this. */
static bool worker_start(struct worker *worker, fz_context *context, fz_document *document,
                         const struct page_info *pages)
{
    worker->context = fz_clone_context(context);
    if (!worker->context)
        return false;
    fz_set_error_callback(worker->context, quiet_error, NULL);
    fz_set_warning_callback(worker->context, print_warning, NULL);
    worker->document = document;
    worker->pages = pages;
    for (int i = 0; i < LIST_SLOTS; ++i)
        worker->lists[i].page = -1;
    worker->event = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (worker->event < 0) {
        fz_drop_context(worker->context);
        return false;
    }
    pthread_mutex_init(&worker->lock, NULL);
    pthread_cond_init(&worker->wake, NULL);
    if (pthread_create(&worker->thread, NULL, worker_main, worker) != 0) {
        close(worker->event);
        pthread_mutex_destroy(&worker->lock);
        pthread_cond_destroy(&worker->wake);
        fz_drop_context(worker->context);
        return false;
    }
    worker->started = true;
    return true;
}

static void free_results(struct result *results, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        free(results[i].pixels);
        free(results[i].error);
    }
}

static void worker_stop(struct worker *worker)
{
    if (!worker->started)
        return;
    pthread_mutex_lock(&worker->lock);
    worker->quit = true;
    worker->cookie.abort = 1;
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
    pthread_join(worker->thread, NULL);
    fz_drop_context(worker->context);
    free(worker->jobs);
    free_results(worker->results, worker->result_count);
    free(worker->results);
    close(worker->event);
    pthread_mutex_destroy(&worker->lock);
    pthread_cond_destroy(&worker->wake);
    worker->started = false;
}

/* Layout */

static int box_width(const fz_irect *box)
{
    return box->x1 - box->x0 > 0 ? box->x1 - box->x0 : 1;
}

static int box_height(const fz_irect *box)
{
    return box->y1 - box->y0 > 0 ? box->y1 - box->y0 : 1;
}

static double window_scale(const struct reader *reader)
{
    double scale = desk_window_scale(&reader->window);
    return scale > 0 ? scale : 1;
}

/* Buffer pixels per point that fit the reference page into width × height. */
static double fit_zoom(const struct reader *reader, int width, int height, int gap, enum fit fit)
{
    double room_width = fmax(width - 2.0 * gap, 1), room_height = fmax(height - 2.0 * gap, 1);
    double zoom = room_width / reader->reference_width;
    if (fit == FIT_PAGE)
        zoom = fmin(zoom, room_height / reader->reference_height);
    return zoom;
}

/* The pages are centred across the wider of the document and the window. */
static int page_left(const struct reader *reader, int index)
{
    int content = reader->document_width > reader->layout_width ? reader->document_width : reader->layout_width;
    return (content - box_width(&reader->boxes[index])) / 2;
}

/* Down from the window's top to the document's when it's shorter. */
static int offset_y(const struct reader *reader)
{
    return reader->document_height < reader->layout_height
               ? (int)((reader->layout_height - reader->document_height) / 2) : 0;
}

/* The page at document height y: the last one starting at or above it,
   counting the gap above each page as its own. */
static int page_at(const struct reader *reader, double y)
{
    int low = 0, high = reader->page_count - 1;
    while (low < high) {
        int middle = low + (high - low + 1) / 2;
        if (reader->tops[middle] - reader->gap <= y)
            low = middle;
        else
            high = middle - 1;
    }
    return low;
}

static struct anchor anchor_at(const struct reader *reader, double x, double y)
{
    double document_y = y + reader->scroll_y - offset_y(reader);
    int index = page_at(reader, document_y);
    const fz_irect *box = &reader->boxes[index];
    double document_x = x + reader->scroll_x;
    return (struct anchor){
        .page = index,
        .fx = (document_x - page_left(reader, index)) / box_width(box),
        .fy = (document_y - reader->tops[index]) / box_height(box),
        .x = x,
        .y = y,
    };
}

static void clamp_scroll(struct reader *reader)
{
    double max_x = fmax(reader->document_width - reader->layout_width, 0);
    double max_y = fmax((double)(reader->document_height - reader->layout_height), 0);
    reader->scroll_x = fmin(fmax(reader->scroll_x, 0), max_x);
    reader->scroll_y = fmin(fmax(reader->scroll_y, 0), max_y);
}

static void apply_anchor(struct reader *reader, const struct anchor *anchor)
{
    const fz_irect *box = &reader->boxes[anchor->page];
    reader->scroll_x = page_left(reader, anchor->page) + anchor->fx * box_width(box) - anchor->x;
    reader->scroll_y = reader->tops[anchor->page] + anchor->fy * box_height(box) + offset_y(reader) - anchor->y;
    clamp_scroll(reader);
}

/* Lay the pages out for a window of width × height buffer pixels, keeping
   anchor still, or else the place at the window's top. Nothing happens
   when neither the size nor the zoom changed. */
static bool relayout(struct reader *reader, int width, int height, const struct anchor *anchor)
{
    double scale = window_scale(reader);
    int gap = (int)lround(GAP * scale);
    double zoom = reader->fit == FIT_NONE ? reader->zoom * scale : fit_zoom(reader, width, height, gap, reader->fit);
    if (reader->laid_out && zoom == reader->layout_zoom && width == reader->layout_width &&
        height == reader->layout_height && gap == reader->gap)
        return true;
    if (!reader->boxes) {
        reader->boxes = malloc((size_t)reader->page_count * sizeof *reader->boxes);
        reader->tops = malloc((size_t)reader->page_count * sizeof *reader->tops);
        if (!reader->boxes || !reader->tops)
            return false;
    }
    struct anchor keep;
    if (!anchor && reader->laid_out) {
        keep = anchor_at(reader, reader->layout_width / 2.0, 0);
        keep.x = width / 2.0;
        anchor = &keep;
    }
    fz_matrix transform = fz_scale((float)zoom, (float)zoom);
    int64_t y = gap;
    int widest = 1;
    for (int i = 0; i < reader->page_count; ++i) {
        reader->boxes[i] = fz_round_rect(fz_transform_rect(reader->pages[i].bounds, transform));
        reader->tops[i] = y;
        y += box_height(&reader->boxes[i]) + gap;
        if (box_width(&reader->boxes[i]) > widest)
            widest = box_width(&reader->boxes[i]);
    }
    reader->document_height = y;
    reader->document_width = widest + 2 * gap;
    reader->gap = gap;
    reader->layout_zoom = zoom;
    reader->zoom = zoom / scale;
    reader->layout_width = width;
    reader->layout_height = height;
    reader->laid_out = true;
    if (reader->start_page >= 0) {
        reader->scroll_y = (double)(reader->tops[reader->start_page] - gap);
        reader->scroll_x = (reader->document_width - width) / 2.0;
        reader->start_page = -1;
        clamp_scroll(reader);
    } else if (anchor) {
        apply_anchor(reader, anchor);
    } else {
        clamp_scroll(reader);
    }
    return true;
}

/* The layout for the window's current size. */
static bool ensure_layout(struct reader *reader)
{
    if (!reader->window.configured)
        return false;
    int width, height;
    desk_window_buffer_size(&reader->window, &width, &height);
    return relayout(reader, width, height, NULL);
}

/* Tiles */

static struct tile *find_tile(struct reader *reader, const struct job *key)
{
    for (size_t i = 0; i < reader->tile_count; ++i)
        if (same_job(&reader->tiles[i].key, key))
            return &reader->tiles[i];
    return NULL;
}

static size_t job_bytes(const struct job *job)
{
    return (size_t)(job->rect.x1 - job->rect.x0) * (size_t)(job->rect.y1 - job->rect.y0) * 4;
}

/* Drop the least recently drawn tiles, but none drawn in the last frame,
   until the cache is within its budget and count. */
static void evict(struct reader *reader)
{
    while (reader->tile_bytes > TILE_BUDGET || reader->tile_count > MAX_TILES) {
        size_t oldest = SIZE_MAX;
        for (size_t i = 0; i < reader->tile_count; ++i)
            if (reader->tiles[i].used < reader->frame &&
                (oldest == SIZE_MAX || reader->tiles[i].used < reader->tiles[oldest].used))
                oldest = i;
        if (oldest == SIZE_MAX)
            return;
        reader->tile_bytes -= job_bytes(&reader->tiles[oldest].key);
        free(reader->tiles[oldest].pixels);
        reader->tiles[oldest] = reader->tiles[--reader->tile_count];
    }
}

static void insert_tile(struct reader *reader, const struct job *key, uint32_t *pixels)
{
    if (find_tile(reader, key) ||
        !reserve((void **)&reader->tiles, &reader->tile_capacity, reader->tile_count + 1, sizeof *reader->tiles)) {
        free(pixels);
        return;
    }
    reader->tiles[reader->tile_count++] = (struct tile){ .key = *key, .pixels = pixels, .used = reader->frame };
    reader->tile_bytes += job_bytes(key);
    evict(reader);
}

static void set_page_error(struct reader *reader, int page, char *error)
{
    if (reader->pages[page].error || !error) {
        free(error);
        return;
    }
    reader->pages[page].error = error;
}

/* Take the worker's finished tiles. */
static void take_results(struct reader *reader)
{
    uint64_t count;
    (void)!read(reader->worker.event, &count, sizeof count);
    struct worker *worker = &reader->worker;
    pthread_mutex_lock(&worker->lock);
    struct result *results = worker->results;
    size_t result_count = worker->result_count;
    worker->results = NULL;
    worker->result_count = worker->result_capacity = 0;
    pthread_mutex_unlock(&worker->lock);
    for (size_t i = 0; i < result_count; ++i) {
        if (results[i].pixels)
            insert_tile(reader, &results[i].job, results[i].pixels);
        else
            set_page_error(reader, results[i].job.page, results[i].error ? results[i].error : strdup("can't render"));
        if (results[i].pixels)
            free(results[i].error);
    }
    free(results);
    desk_window_redraw(&reader->window);
}

/* The tile of page index at column, row of its box, at the layout's zoom. */
static struct job tile_key(const struct reader *reader, int index, int column, int row)
{
    const fz_irect *box = &reader->boxes[index];
    struct job key = { .page = index, .zoom = reader->layout_zoom };
    key.rect.x0 = box->x0 + column * TILE;
    key.rect.y0 = box->y0 + row * TILE;
    key.rect.x1 = key.rect.x0 + TILE < box->x1 ? key.rect.x0 + TILE : box->x1;
    key.rect.y1 = key.rect.y0 + TILE < box->y1 ? key.rect.y0 + TILE : box->y1;
    return key;
}

/* Ask for the missing tiles of the document area x0..x1 × y0..y1 (document
   pixels), in reading order. */
static void want_area(struct reader *reader, double x0, double y0, double x1, double y1)
{
    if (y1 <= 0 || y0 >= reader->document_height)
        return;
    for (int i = page_at(reader, y0); i < reader->page_count && reader->tops[i] < y1; ++i) {
        if (reader->pages[i].error)
            continue;
        const fz_irect *box = &reader->boxes[i];
        double left = page_left(reader, i), top = (double)reader->tops[i];
        double vx0 = fmax(x0, left) - left, vx1 = fmin(x1, left + box_width(box)) - left;
        double vy0 = fmax(y0, top) - top, vy1 = fmin(y1, top + box_height(box)) - top;
        if (vx0 >= vx1 || vy0 >= vy1)
            continue;
        for (int row = (int)(vy0 / TILE); row <= (int)((vy1 - 1) / TILE); ++row) {
            for (int column = (int)(vx0 / TILE); column <= (int)((vx1 - 1) / TILE); ++column) {
                struct job key = tile_key(reader, i, column, row);
                if (key.rect.x0 >= key.rect.x1 || key.rect.y0 >= key.rect.y1 || find_tile(reader, &key))
                    continue;
                if (!reserve((void **)&reader->wanted, &reader->wanted_capacity, reader->wanted_count + 1,
                             sizeof *reader->wanted))
                    return;
                reader->wanted[reader->wanted_count++] = key;
            }
        }
    }
}

/* Give the worker the wanted tiles, unless they're what it already has.
   The tile it's on carries on if it's still wanted, and stops otherwise. */
static void submit(struct reader *reader)
{
    if (reader->wanted_count == reader->sent_count) {
        bool same = true;
        for (size_t i = 0; same && i < reader->wanted_count; ++i)
            same = same_job(&reader->wanted[i], &reader->sent[i]);
        if (same)
            return;
    }
    struct worker *worker = &reader->worker;
    pthread_mutex_lock(&worker->lock);
    if (!reserve((void **)&worker->jobs, &worker->job_capacity, reader->wanted_count, sizeof *worker->jobs)) {
        pthread_mutex_unlock(&worker->lock);
        return;
    }
    bool current_wanted = false;
    worker->job_count = 0;
    for (size_t i = reader->wanted_count; i-- > 0;) {
        if (worker->busy && same_job(&reader->wanted[i], &worker->current)) {
            current_wanted = true;
            continue;
        }
        worker->jobs[worker->job_count++] = reader->wanted[i];
    }
    if (worker->busy && !current_wanted)
        worker->cookie.abort = 1;
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);

    if (reserve((void **)&reader->sent, &reader->sent_capacity, reader->wanted_count, sizeof *reader->sent)) {
        memcpy(reader->sent, reader->wanted, reader->wanted_count * sizeof *reader->sent);
        reader->sent_count = reader->wanted_count;
    } else {
        reader->sent_count = 0;
    }
}

/* Painting */

static void fill(uint32_t *pixels, int width, int x0, int y0, int x1, int y1, uint32_t color)
{
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            pixels[(size_t)y * width + x] = color;
}

/* Copy a tile with its top-left at x, y, inside the clip rectangle. */
static void copy_tile(uint32_t *pixels, int width, const struct tile *tile, int x, int y, int cx0, int cy0,
                      int cx1, int cy1)
{
    int tile_width = tile->key.rect.x1 - tile->key.rect.x0, tile_height = tile->key.rect.y1 - tile->key.rect.y0;
    int x0 = x > cx0 ? x : cx0, y0 = y > cy0 ? y : cy0;
    int x1 = x + tile_width < cx1 ? x + tile_width : cx1, y1 = y + tile_height < cy1 ? y + tile_height : cy1;
    if (x0 >= x1 || y0 >= y1)
        return;
    for (int row = y0; row < y1; ++row)
        memcpy(pixels + (size_t)row * width + x0, tile->pixels + (size_t)(row - y) * tile_width + (x0 - x),
               (size_t)(x1 - x0) * 4);
}

/* Draw a tile rendered at another zoom, scaled by ratio (nearest pixel),
   for a page whose box at the current zoom has its corner at x, y. */
static void draw_scaled(uint32_t *pixels, int width, const struct tile *tile, double ratio, const fz_irect *box,
                        int x, int y, int cx0, int cy0, int cx1, int cy1)
{
    const fz_irect *rect = &tile->key.rect;
    int tile_width = rect->x1 - rect->x0, tile_height = rect->y1 - rect->y0;
    int x0 = x + (int)floor(rect->x0 * ratio) - box->x0, x1 = x + (int)ceil(rect->x1 * ratio) - box->x0;
    int y0 = y + (int)floor(rect->y0 * ratio) - box->y0, y1 = y + (int)ceil(rect->y1 * ratio) - box->y0;
    if (x0 < cx0)
        x0 = cx0;
    if (y0 < cy0)
        y0 = cy0;
    if (x1 > cx1)
        x1 = cx1;
    if (y1 > cy1)
        y1 = cy1;
    if (x0 >= x1 || y0 >= y1)
        return;
    int *columns = malloc((size_t)(x1 - x0) * sizeof *columns);
    if (!columns)
        return;
    for (int column = x0; column < x1; ++column) {
        int u = (int)floor((column - x + box->x0 + 0.5) / ratio) - rect->x0;
        columns[column - x0] = u < 0 ? 0 : u >= tile_width ? tile_width - 1 : u;
    }
    for (int row = y0; row < y1; ++row) {
        int v = (int)floor((row - y + box->y0 + 0.5) / ratio) - rect->y0;
        v = v < 0 ? 0 : v >= tile_height ? tile_height - 1 : v;
        const uint32_t *source = tile->pixels + (size_t)v * tile_width;
        uint32_t *target = pixels + (size_t)row * width;
        for (int column = x0; column < x1; ++column)
            target[column] = source[columns[column - x0]];
    }
    free(columns);
}

/* Draw page index with its box's corner at x, y, clipped to the window. */
static void paint_page(struct reader *reader, uint32_t *pixels, int width, int height, int index, int x, int y)
{
    const fz_irect *box = &reader->boxes[index];
    int cx0 = x > 0 ? x : 0, cy0 = y > 0 ? y : 0;
    int cx1 = x + box_width(box) < width ? x + box_width(box) : width;
    int cy1 = y + box_height(box) < height ? y + box_height(box) : height;
    if (cx0 >= cx1 || cy0 >= cy1)
        return;
    if (reader->pages[index].error) {
        fill(pixels, width, cx0, cy0, cx1, cy1, FAILED_PAGE);
        return;
    }
    int first_column = (cx0 - x) / TILE, last_column = (cx1 - 1 - x) / TILE;
    int first_row = (cy0 - y) / TILE, last_row = (cy1 - 1 - y) / TILE;
    bool complete = true;
    for (int row = first_row; complete && row <= last_row; ++row)
        for (int column = first_column; complete && column <= last_column; ++column) {
            struct job key = tile_key(reader, index, column, row);
            complete = find_tile(reader, &key) != NULL;
        }
    if (!complete) {
        /* White until the tiles arrive, with the nearest other zoom's
           tiles scaled meanwhile. */
        fill(pixels, width, cx0, cy0, cx1, cy1, PAGE_WHITE);
        double best = 0;
        for (size_t i = 0; i < reader->tile_count; ++i) {
            const struct tile *tile = &reader->tiles[i];
            if (tile->key.page == index && tile->key.zoom != reader->layout_zoom &&
                (best == 0 || fabs(log(tile->key.zoom / reader->layout_zoom)) < fabs(log(best / reader->layout_zoom))))
                best = tile->key.zoom;
        }
        for (size_t i = 0; best != 0 && i < reader->tile_count; ++i) {
            struct tile *tile = &reader->tiles[i];
            if (tile->key.page == index && tile->key.zoom == best) {
                draw_scaled(pixels, width, tile, reader->layout_zoom / best, box, x, y, cx0, cy0, cx1, cy1);
                tile->used = reader->frame;
            }
        }
    }
    for (int row = first_row; row <= last_row; ++row) {
        for (int column = first_column; column <= last_column; ++column) {
            struct job key = tile_key(reader, index, column, row);
            struct tile *tile = find_tile(reader, &key);
            if (!tile)
                continue;
            copy_tile(pixels, width, tile, x + key.rect.x0 - box->x0, y + key.rect.y0 - box->y0, cx0, cy0, cx1,
                      cy1);
            tile->used = reader->frame;
        }
    }
}

/* How opaque the page counter is now: fully for a while after the last
   move, then fading. */
static double counter_alpha(const struct reader *reader, int64_t now)
{
    if (!reader->counter_since)
        return 0;
    int64_t age = now - reader->counter_since;
    if (age < COUNTER_HOLD)
        return 1;
    if (age < COUNTER_HOLD + COUNTER_FADE)
        return 1 - (double)(age - COUNTER_HOLD) / COUNTER_FADE;
    return 0;
}

static uint32_t with_alpha(uint32_t rgb, double alpha)
{
    return (uint32_t)lround(alpha * 255) << 24 | rgb;
}

/* "12 / 340" in the bottom-right corner. */
static void paint_counter(struct reader *reader, uint32_t *pixels, int width, int height, double alpha)
{
    double scale = window_scale(reader);
    if (reader->font && reader->font_scale != scale) {
        if (desk_font_resize(reader->font, COUNTER_SIZE * scale) != 0) {
            desk_font_close(reader->font);
            reader->font = NULL;
        }
        reader->font_scale = scale;
    }
    if (!reader->font)
        return;
    char text[64];
    int length = snprintf(text, sizeof text, "%d / %d", reader->current + 1, reader->page_count);
    DeskFontMetrics metrics = desk_font_metrics(reader->font);
    int pad_x = (int)lround(8 * scale), pad_y = (int)lround(4 * scale), margin = (int)lround(12 * scale);
    int box_w = desk_text_width(reader->font, text, (size_t)length) + 2 * pad_x;
    int box_h = metrics.height + 2 * pad_y;
    int x = width - box_w - margin, y = height - box_h - margin;
    DeskCanvas canvas = desk_canvas(pixels, width, height);
    desk_canvas_fill(&canvas, x, y, box_w, box_h, with_alpha(COUNTER_BACKGROUND, alpha * 0.85));
    desk_text_draw(reader->font, &canvas, x + pad_x, y + pad_y + metrics.ascent, text, (size_t)length,
                   with_alpha(COUNTER_TEXT, alpha));
}

static void paint(struct reader *reader, uint32_t *pixels, int width, int height)
{
    ++reader->frame;
    fill(pixels, width, 0, 0, width, height, BACKGROUND);
    if (!relayout(reader, width, height, NULL))
        return;
    int64_t scroll_y = llround(reader->scroll_y);
    int scroll_x = (int)lround(reader->scroll_x), offset = offset_y(reader);
    for (int i = page_at(reader, (double)scroll_y - offset);
         i < reader->page_count && reader->tops[i] - scroll_y + offset < height; ++i)
        paint_page(reader, pixels, width, height, i, page_left(reader, i) - scroll_x,
                   (int)(reader->tops[i] - scroll_y + offset));
    reader->current = page_at(reader, (double)scroll_y - offset + height / 2.0);

    /* What's on screen first, then a screen ahead, then a screen behind. */
    double top = (double)scroll_y - offset, left = scroll_x;
    reader->wanted_count = 0;
    want_area(reader, left, top, left + width, top + height);
    want_area(reader, left, top + height, left + width, top + 2.0 * height);
    want_area(reader, left, top - height, left + width, top);
    submit(reader);

    int64_t now = now_ms();
    if (reader->scroll_y != reader->shown_scroll_y || reader->layout_zoom != reader->shown_zoom) {
        reader->counter_since = now;
        reader->shown_scroll_y = reader->scroll_y;
        reader->shown_zoom = reader->layout_zoom;
    }
    double alpha = counter_alpha(reader, now);
    if (alpha > 0)
        paint_counter(reader, pixels, width, height, alpha);
    else
        reader->counter_since = 0;
}

static const char *base_name(const char *path)
{
    if (strcmp(path, "-") == 0)
        return "stdin";
    const char *slash = strrchr(path, '/');
    return slash && slash[1] ? slash + 1 : path;
}

/* "name — page N of M — 125%", with the page's error after it. */
static void update_title(struct reader *reader)
{
    char title[512];
    int length = snprintf(title, sizeof title, "%s — page %d of %d — %.0f%%", base_name(reader->path),
                          reader->current + 1, reader->page_count, reader->zoom / ACTUAL_SIZE * 100);
    const char *error = reader->pages[reader->current].error;
    if (error && length > 0 && (size_t)length < sizeof title)
        snprintf(title + length, sizeof title - (size_t)length, " — %s", error);
    desk_window_set_title(&reader->window, title);
}

/* DeskWindow's draw: paint into a free buffer and commit it. */
static void draw(void *data, DeskWindow *window)
{
    struct reader *reader = data;
    DeskBuffer *buffer = desk_window_buffer(window, WL_SHM_FORMAT_XRGB8888);
    if (!buffer)
        return; /* Both busy: retried after a release. */
    paint(reader, buffer->pixels, buffer->width, buffer->height);
    update_title(reader);
    desk_window_commit(window, buffer);
    /* While the counter fades, draw every frame. */
    double alpha = counter_alpha(reader, now_ms());
    if (alpha > 0 && alpha < 1)
        desk_window_redraw(window);
}

/* Actions */

static void scroll_by(struct reader *reader, double dx, double dy)
{
    if (!ensure_layout(reader))
        return;
    reader->scroll_x += dx;
    reader->scroll_y += dy;
    clamp_scroll(reader);
    desk_window_redraw(&reader->window);
}

static void scroll_to(struct reader *reader, double y)
{
    if (!ensure_layout(reader))
        return;
    reader->scroll_y = y;
    clamp_scroll(reader);
    desk_window_redraw(&reader->window);
}

/* Zoom to zoom (logical pixels per point), keeping the document point at
   buffer pixel x, y still. */
static void zoom_at(struct reader *reader, double zoom, double x, double y)
{
    if (!ensure_layout(reader))
        return;
    double scale = window_scale(reader);
    double lowest = fmin(MIN_ZOOM * ACTUAL_SIZE,
                         fit_zoom(reader, reader->layout_width, reader->layout_height, reader->gap, FIT_PAGE) / scale);
    zoom = fmin(fmax(zoom, lowest), MAX_ZOOM * ACTUAL_SIZE);
    if (zoom == reader->zoom && reader->fit == FIT_NONE)
        return;
    struct anchor anchor = anchor_at(reader, x, y);
    reader->fit = FIT_NONE;
    reader->zoom = zoom;
    relayout(reader, reader->layout_width, reader->layout_height, &anchor);
    desk_window_redraw(&reader->window);
}

/* Buffer pixels per logical surface unit. */
static double buffer_units(const struct reader *reader)
{
    int width, height;
    desk_window_buffer_size(&reader->window, &width, &height);
    return reader->window.width > 0 ? (double)width / reader->window.width : 1;
}

/* Around the pointer when it's over the window, else the window's centre. */
static void zoom_step(struct reader *reader, double factor)
{
    if (!ensure_layout(reader))
        return;
    double units = buffer_units(reader);
    double x = reader->pointer_inside ? reader->pointer_x * units : reader->layout_width / 2.0;
    double y = reader->pointer_inside ? reader->pointer_y * units : reader->layout_height / 2.0;
    zoom_at(reader, reader->zoom * factor, x, y);
}

static void set_fit(struct reader *reader, enum fit fit)
{
    reader->fit = fit;
    ensure_layout(reader);
    desk_window_redraw(&reader->window);
}

/* The page at the window's top edge. */
static int top_page(const struct reader *reader)
{
    return page_at(reader, reader->scroll_y - offset_y(reader) + 0.5);
}

static void go_to_page(struct reader *reader, int index)
{
    if (!ensure_layout(reader))
        return;
    if (index < 0)
        index = 0;
    if (index >= reader->page_count)
        index = reader->page_count - 1;
    scroll_to(reader, (double)(reader->tops[index] - reader->gap));
}

/* To the previous page's top, or this one's when it's partly scrolled past. */
static void page_up(struct reader *reader)
{
    if (!ensure_layout(reader))
        return;
    int index = top_page(reader);
    if (reader->scroll_y <= reader->tops[index] - reader->gap + 0.5)
        --index;
    go_to_page(reader, index);
}

static bool wider_than_window(const struct reader *reader)
{
    return reader->document_width > reader->layout_width;
}

/* Handle a key press. Return whether holding it should repeat. */
static bool key_action(struct reader *reader, xkb_keysym_t sym)
{
    if (!ensure_layout(reader))
        return false;
    bool shift = desk_keyboard_mods(&reader->keyboard) & DESK_MOD_SHIFT;
    double scale = window_scale(reader);
    double step = SCROLL_STEP * scale;
    switch (sym) {
    case XKB_KEY_q:
    case XKB_KEY_Escape:
        reader->running = false;
        return false;
    case XKB_KEY_Next:
    case XKB_KEY_KP_Next:
        go_to_page(reader, top_page(reader) + 1);
        return true;
    case XKB_KEY_Prior:
    case XKB_KEY_KP_Prior:
        page_up(reader);
        return true;
    case XKB_KEY_Right:
        if (wider_than_window(reader))
            scroll_by(reader, step, 0);
        else
            go_to_page(reader, top_page(reader) + 1);
        return true;
    case XKB_KEY_Left:
        if (wider_than_window(reader))
            scroll_by(reader, -step, 0);
        else
            page_up(reader);
        return true;
    case XKB_KEY_l:
        scroll_by(reader, step, 0);
        return true;
    case XKB_KEY_h:
        scroll_by(reader, -step, 0);
        return true;
    case XKB_KEY_space:
        scroll_by(reader, 0, (shift ? -1 : 1) * reader->layout_height * (1 - SCREEN_OVERLAP));
        return true;
    case XKB_KEY_Down:
    case XKB_KEY_j:
        scroll_by(reader, 0, step);
        return true;
    case XKB_KEY_Up:
    case XKB_KEY_k:
        scroll_by(reader, 0, -step);
        return true;
    case XKB_KEY_Home:
    case XKB_KEY_KP_Home:
        scroll_to(reader, 0);
        return false;
    case XKB_KEY_End:
    case XKB_KEY_KP_End:
        scroll_to(reader, (double)reader->document_height);
        return false;
    case XKB_KEY_plus:
    case XKB_KEY_equal:
    case XKB_KEY_KP_Add:
        zoom_step(reader, ZOOM_STEP);
        return true;
    case XKB_KEY_minus:
    case XKB_KEY_KP_Subtract:
        zoom_step(reader, 1 / ZOOM_STEP);
        return true;
    case XKB_KEY_w:
        set_fit(reader, FIT_WIDTH);
        return false;
    case XKB_KEY_z:
        set_fit(reader, FIT_PAGE);
        return false;
    case XKB_KEY_0:
    case XKB_KEY_KP_0:
        zoom_step(reader, ACTUAL_SIZE / reader->zoom);
        return false;
    default:
        return false;
    }
}

/* Window */

/* When the compositor leaves the size to page (floating): most of the
   output's height, as wide as the usual page is at that height. */
static void initial_size(void *data, DeskWindow *window, int *width, int *height)
{
    const struct reader *reader = data;
    int bound_width = window->bounds_width, bound_height = window->bounds_height;
    *height = (int)lround((bound_height > 0 ? bound_height : FALLBACK_HEIGHT) * INITIAL_SHARE);
    double aspect = reader->reference_width / reader->reference_height;
    *width = (int)lround((*height - 2 * GAP) * aspect) + 2 * GAP;
    if (bound_width > 0 && *width > bound_width * INITIAL_SHARE)
        *width = (int)lround(bound_width * INITIAL_SHARE);
    if (*width < 200)
        *width = 200;
}

static void window_close(void *data, DeskWindow *window)
{
    (void)window;
    struct reader *reader = data;
    reader->running = false;
}

static const DeskWindowListener window_listener = {
    .draw = draw,
    .close = window_close,
    .initial_size = initial_size,
};

/* Keyboard */

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard, uint32_t format, int32_t fd, uint32_t size)
{
    (void)keyboard;
    struct reader *reader = data;
    desk_keyboard_keymap(&reader->keyboard, format, fd, size);
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                           struct wl_surface *surface, struct wl_array *keys)
{
    (void)data;
    (void)keyboard;
    (void)serial;
    (void)surface;
    (void)keys;
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface)
{
    (void)keyboard;
    (void)serial;
    (void)surface;
    struct reader *reader = data;
    desk_repeat_cancel(&reader->repeat);
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t time,
                         uint32_t key, uint32_t state)
{
    (void)keyboard;
    (void)serial;
    (void)time;
    struct reader *reader = data;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
        desk_repeat_release(&reader->repeat, key);
        return;
    }
    if (!reader->keyboard.state)
        return;
    bool repeats = key_action(reader, desk_keyboard_sym(&reader->keyboard, key));
    if (repeats && desk_keyboard_repeats(&reader->keyboard, key))
        desk_repeat_start(&reader->repeat, key);
    else
        desk_repeat_cancel(&reader->repeat);
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t depressed,
                               uint32_t latched, uint32_t locked, uint32_t group)
{
    (void)keyboard;
    (void)serial;
    struct reader *reader = data;
    desk_keyboard_modifiers(&reader->keyboard, depressed, latched, locked, group);
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard, int32_t rate, int32_t delay)
{
    (void)keyboard;
    struct reader *reader = data;
    desk_repeat_info(&reader->repeat, rate, delay);
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

/* Pointer */

static void set_cursor(struct reader *reader, enum wp_cursor_shape_device_v1_shape shape)
{
    if (reader->cursor_shape)
        wp_cursor_shape_device_v1_set_shape(reader->cursor_shape, reader->pointer_serial, shape);
}

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface,
                          wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    (void)surface;
    struct reader *reader = data;
    reader->pointer_serial = serial;
    reader->pointer_inside = true;
    reader->pointer_x = wl_fixed_to_double(x);
    reader->pointer_y = wl_fixed_to_double(y);
    set_cursor(reader, reader->dragging ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING
                                        : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface)
{
    (void)pointer;
    (void)serial;
    (void)surface;
    struct reader *reader = data;
    reader->pointer_inside = false;
    reader->dragging = false;
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    (void)time;
    struct reader *reader = data;
    double new_x = wl_fixed_to_double(x), new_y = wl_fixed_to_double(y);
    if (reader->dragging) {
        double units = buffer_units(reader);
        /* The document follows the pointer. */
        scroll_by(reader, (reader->pointer_x - new_x) * units, (reader->pointer_y - new_y) * units);
    }
    reader->pointer_x = new_x;
    reader->pointer_y = new_y;
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time,
                           uint32_t button, uint32_t state)
{
    (void)pointer;
    (void)serial;
    (void)time;
    struct reader *reader = data;
    bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (button == BTN_MIDDLE) {
        reader->dragging = pressed;
        set_cursor(reader, pressed ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING
                                   : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
        return;
    }
    if (!pressed || !ensure_layout(reader))
        return;
    /* The side buttons turn pages until 0.3 makes them back and forward. */
    if (button == BTN_EXTRA || button == BTN_FORWARD)
        go_to_page(reader, top_page(reader) + 1);
    else if (button == BTN_SIDE || button == BTN_BACK)
        page_up(reader);
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis, wl_fixed_t value)
{
    (void)pointer;
    (void)time;
    struct reader *reader = data;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
        reader->axis_y += wl_fixed_to_double(value);
    else
        reader->axis_x += wl_fixed_to_double(value);
}

static void pointer_axis_value120(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t value120)
{
    (void)pointer;
    struct reader *reader = data;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
        reader->axis_y120 += value120;
    else
        reader->axis_x120 += value120;
    reader->axis_wheel = true;
}

/* Scrolling moves through the document: a wheel by WHEEL_STEP a notch, a
   touchpad by its distance. Shift turns it sideways, and Ctrl zooms around
   the pointer instead. */
static void pointer_frame(void *data, struct wl_pointer *pointer)
{
    (void)pointer;
    struct reader *reader = data;
    double dx, dy;
    if (reader->axis_wheel) {
        dx = reader->axis_x120 / 120.0 * WHEEL_STEP;
        dy = reader->axis_y120 / 120.0 * WHEEL_STEP;
    } else {
        dx = reader->axis_x;
        dy = reader->axis_y;
    }
    bool wheel = reader->axis_wheel;
    reader->axis_x = reader->axis_y = 0;
    reader->axis_x120 = reader->axis_y120 = 0;
    reader->axis_wheel = false;
    if (dx == 0 && dy == 0)
        return;
    unsigned mods = desk_keyboard_mods(&reader->keyboard);
    double units = buffer_units(reader);
    if (mods & DESK_MOD_CTRL) {
        double factor = wheel ? pow(ZOOM_STEP, -dy / WHEEL_STEP) : pow(2, -dy / SMOOTH_ZOOM);
        zoom_at(reader, reader->zoom * factor, reader->pointer_x * units, reader->pointer_y * units);
        return;
    }
    if (mods & DESK_MOD_SHIFT && dx == 0) {
        dx = dy;
        dy = 0;
    }
    scroll_by(reader, dx * units, dy * units);
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source)
{
    (void)data;
    (void)pointer;
    (void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis)
{
    (void)data;
    (void)pointer;
    (void)time;
    (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t discrete)
{
    (void)data;
    (void)pointer;
    (void)axis;
    (void)discrete;
}

static void pointer_axis_relative_direction(void *data, struct wl_pointer *pointer, uint32_t axis,
                                            uint32_t direction)
{
    (void)data;
    (void)pointer;
    (void)axis;
    (void)direction;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
    .frame = pointer_frame,
    .axis_source = pointer_axis_source,
    .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete,
    .axis_value120 = pointer_axis_value120,
    .axis_relative_direction = pointer_axis_relative_direction,
};

/* Seat */

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t capabilities)
{
    struct reader *reader = data;
    bool has_keyboard = capabilities & WL_SEAT_CAPABILITY_KEYBOARD;
    if (has_keyboard && !reader->wl_keyboard) {
        reader->wl_keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(reader->wl_keyboard, &keyboard_listener, reader);
    } else if (!has_keyboard && reader->wl_keyboard) {
        desk_repeat_cancel(&reader->repeat);
        wl_keyboard_release(reader->wl_keyboard);
        reader->wl_keyboard = NULL;
    }

    bool has_pointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
    if (has_pointer && !reader->pointer) {
        reader->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(reader->pointer, &pointer_listener, reader);
        if (reader->cursor_shape_manager)
            reader->cursor_shape = wp_cursor_shape_manager_v1_get_pointer(reader->cursor_shape_manager,
                                                                          reader->pointer);
    } else if (!has_pointer && reader->pointer) {
        if (reader->cursor_shape)
            wp_cursor_shape_device_v1_destroy(reader->cursor_shape);
        reader->cursor_shape = NULL;
        wl_pointer_release(reader->pointer);
        reader->pointer = NULL;
        reader->dragging = false;
        reader->pointer_inside = false;
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)data;
    (void)seat;
    (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

/* Registry */

static uint32_t min_version(uint32_t offered, uint32_t wanted)
{
    return offered < wanted ? offered : wanted;
}

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                            uint32_t version)
{
    struct reader *reader = data;
    if (desk_globals_bind(&reader->globals, registry, name, interface, version)) {
        return;
    } else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0) {
        reader->cursor_shape_manager = wl_registry_bind(registry, name, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (strcmp(interface, wl_seat_interface.name) == 0 && !reader->seat) {
        /* Version 8 adds axis_value120 for wheel notches. */
        reader->seat = wl_registry_bind(registry, name, &wl_seat_interface, min_version(version, 8));
        wl_seat_add_listener(reader->seat, &seat_listener, reader);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static bool open_window(struct reader *reader)
{
    reader->display = wl_display_connect(NULL);
    if (!reader->display) {
        fprintf(stderr, "page: cannot connect to the Wayland display\n");
        return false;
    }
    if (desk_keyboard_open(&reader->keyboard) != 0) {
        fprintf(stderr, "page: out of memory\n");
        return false;
    }
    reader->registry = wl_display_get_registry(reader->display);
    wl_registry_add_listener(reader->registry, &registry_listener, reader);
    if (wl_display_roundtrip(reader->display) < 0) {
        fprintf(stderr, "page: lost the Wayland connection\n");
        return false;
    }
    const char *missing = desk_globals_missing(&reader->globals);
    if (missing) {
        fprintf(stderr, "page: the compositor doesn't offer %s\n", missing);
        return false;
    }
    /* The seat's capabilities may have arrived before the cursor shape manager. */
    if (reader->pointer && reader->cursor_shape_manager && !reader->cursor_shape)
        reader->cursor_shape = wp_cursor_shape_manager_v1_get_pointer(reader->cursor_shape_manager, reader->pointer);

    if (!desk_window_open(&reader->window, &reader->globals, "page", &window_listener, reader)) {
        fprintf(stderr, "page: out of memory\n");
        return false;
    }
    update_title(reader);
    return true;
}

static void close_window(struct reader *reader)
{
    desk_window_close(&reader->window);
    if (reader->cursor_shape)
        wp_cursor_shape_device_v1_destroy(reader->cursor_shape);
    if (reader->pointer)
        wl_pointer_release(reader->pointer);
    if (reader->wl_keyboard)
        wl_keyboard_release(reader->wl_keyboard);
    desk_keyboard_close(&reader->keyboard);
    if (reader->cursor_shape_manager)
        wp_cursor_shape_manager_v1_destroy(reader->cursor_shape_manager);
    if (reader->seat)
        wl_seat_destroy(reader->seat);
    desk_globals_finish(&reader->globals);
    if (reader->registry)
        wl_registry_destroy(reader->registry);
    if (reader->display)
        wl_display_disconnect(reader->display);
}

/* Dispatch Wayland events, key repeats and rendered tiles until the window
   closes. */
static bool run(struct reader *reader)
{
    struct wl_display *display = reader->display;
    while (reader->running) {
        while (wl_display_prepare_read(display) != 0) {
            if (wl_display_dispatch_pending(display) < 0)
                return false;
        }
        if (wl_display_flush(display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(display);
            return false;
        }
        /* Wake when the counter should start fading. */
        int timeout = -1;
        int64_t now = now_ms();
        if (reader->counter_since && now < reader->counter_since + COUNTER_HOLD)
            timeout = (int)(reader->counter_since + COUNTER_HOLD - now) + 1;
        struct pollfd fds[3] = {
            { .fd = wl_display_get_fd(display), .events = POLLIN },
            { .fd = reader->repeat.fd, .events = POLLIN },
            { .fd = reader->worker.event, .events = POLLIN },
        };
        int ready = poll(fds, 3, timeout);
        if (ready < 0) {
            wl_display_cancel_read(display);
            if (errno == EINTR)
                continue;
            return false;
        }
        if (fds[0].revents & POLLIN) {
            if (wl_display_read_events(display) < 0)
                return false;
        } else {
            wl_display_cancel_read(display);
            if (fds[0].revents & (POLLERR | POLLHUP))
                return false;
        }
        if (wl_display_dispatch_pending(display) < 0)
            return false;

        if (reader->repeat.fd >= 0 && fds[1].revents & POLLIN) {
            unsigned count = desk_repeat_fired(&reader->repeat);
            if (count > MAX_REPEATS)
                count = MAX_REPEATS;
            for (unsigned i = 0; i < count && reader->repeat.active && reader->keyboard.state; ++i)
                key_action(reader, desk_keyboard_sym(&reader->keyboard, reader->repeat.key));
        }
        if (fds[2].revents & POLLIN)
            take_results(reader);
        if (ready == 0 && timeout >= 0)
            desk_window_redraw(&reader->window);
        /* A buffer may have been released since a skipped draw. */
        desk_window_update(&reader->window);
    }
    return true;
}

/* Main */

static void usage(FILE *stream)
{
    fputs("Usage: page [-p PAGE] FILE\n"
          "Read a PDF. FILE \"-\" reads standard input.\n"
          "\n"
          "  -p, --page PAGE  Open on page PAGE (counting from 1)\n"
          "  -h, --help       Show this help\n"
          "  -v, --version    Show the version\n"
          "\n"
          "Keys:\n"
          "  Down, Up, j, k     Scroll (also the wheel, touchpad and middle-button drag)\n"
          "  Space, Shift+Space Down or up a screen\n"
          "  Page Down, Page Up Next, previous page (also Right and Left)\n"
          "  h, l               Scroll sideways (also Shift+wheel)\n"
          "  Home, End          Start, end of the document\n"
          "  + = -              Zoom in or out (also Ctrl+wheel, around the pointer)\n"
          "  w, z, 0            Fit width, fit page, 100%\n"
          "  q, Escape          Close\n",
          stream);
}

static bool parse_page(const char *text, long *page)
{
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end || value < 1)
        return false;
    *page = value;
    return true;
}

static void free_reader(struct reader *reader)
{
    worker_stop(&reader->worker);
    for (size_t i = 0; i < reader->tile_count; ++i)
        free(reader->tiles[i].pixels);
    free(reader->tiles);
    free(reader->sent);
    free(reader->wanted);
    free(reader->boxes);
    free(reader->tops);
    if (reader->font)
        desk_font_close(reader->font);
    for (int i = 0; reader->pages && i < reader->page_count; ++i)
        free(reader->pages[i].error);
    free(reader->pages);
    fz_drop_document(reader->context, reader->document);
    fz_drop_context(reader->context);
    free(reader->stdin_data);
    for (int i = 0; i < FZ_LOCK_MAX; ++i)
        pthread_mutex_destroy(&reader->mutexes[i]);
}

/* The context, with locks so the worker can share it. */
static bool new_context(struct reader *reader)
{
    for (int i = 0; i < FZ_LOCK_MAX; ++i)
        pthread_mutex_init(&reader->mutexes[i], NULL);
    reader->locks = (fz_locks_context){ .user = reader->mutexes, .lock = lock_mupdf, .unlock = unlock_mupdf };
    reader->context = fz_new_context(NULL, &reader->locks, FZ_STORE_DEFAULT);
    if (!reader->context)
        return false;
    fz_set_error_callback(reader->context, quiet_error, NULL);
    fz_set_warning_callback(reader->context, print_warning, NULL);
    return true;
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"page", required_argument, NULL, 'p'},
        {"help", no_argument, NULL, 'h'},
        {"version", no_argument, NULL, 'v'},
        {0},
    };
    long page = 1;
    int option;
    while ((option = getopt_long(argc, argv, "p:hv", options, NULL)) != -1) {
        switch (option) {
        case 'p':
            if (!parse_page(optarg, &page)) {
                fprintf(stderr, "page: -p needs a page number from 1, not %s\n", optarg);
                return EXIT_USAGE;
            }
            break;
        case 'h': usage(stdout); return EXIT_CLOSED;
        case 'v': puts("page " PAGE_VERSION); return EXIT_CLOSED;
        default: usage(stderr); return EXIT_USAGE;
        }
    }
    if (argc - optind != 1) {
        usage(stderr);
        return EXIT_USAGE;
    }

    struct reader reader = {
        .path = argv[optind], .repeat = { .fd = -1 }, .worker = { .event = -1 }, .running = true,
        .fit = FIT_WIDTH, .zoom = ACTUAL_SIZE,
    };
    if (!new_context(&reader)) {
        fprintf(stderr, "page: out of memory\n");
        free_reader(&reader);
        return EXIT_FAILED;
    }
    int status = EXIT_CLOSED;
    char error[256];
    if (!open_document(&reader, error, sizeof error)) {
        fprintf(stderr, "page: %s: %s\n", strcmp(reader.path, "-") == 0 ? "stdin" : reader.path, error);
        free_reader(&reader);
        return EXIT_FAILED;
    }
    reader.start_page = page > reader.page_count ? reader.page_count - 1 : (int)page - 1;
    reader.current = reader.start_page;
    if (!worker_start(&reader.worker, reader.context, reader.document, reader.pages)) {
        fprintf(stderr, "page: can't start the rendering thread\n");
        free_reader(&reader);
        return EXIT_FAILED;
    }
    reader.font = desk_font_open("sans-serif", COUNTER_SIZE, error, sizeof error);
    reader.font_scale = 1;
    if (!reader.font)
        fprintf(stderr, "page: no page counter: %s\n", error);

    int repeat_error = desk_repeat_open(&reader.repeat);
    if (repeat_error)
        fprintf(stderr, "page: no key repeat: %s\n", strerror(repeat_error));
    if (!open_window(&reader)) {
        status = EXIT_FAILED;
    } else if (!run(&reader)) {
        fprintf(stderr, "page: lost the Wayland connection\n");
        status = EXIT_FAILED;
    }
    close_window(&reader);
    desk_repeat_close(&reader.repeat);
    free_reader(&reader);
    return status;
}
