#define _GNU_SOURCE
#include "page.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <spawn.h>
#include <sys/wait.h>
#include <getopt.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_STDIN_BYTES ((size_t)1 << 30)
/* Documents MuPDF lays out (EPUB, DOCX, ODT, markdown) get this width in
   points, about 75 characters of 12-point text, 667 pixels at 100%. */
#define LAYOUT_WIDTH 500.0f
#define LAYOUT_HEIGHT 700.0f   /* Their pages' height. */
#define LAYOUT_EM 12.0f
#define SHEET_MARGIN 24.0f     /* Below the last of the sheet's content. */
#define MAX_TILES 1024 /* So lookups stay quick when tiny pages fill the cache. */
#define PAGE_WHITE 0xffffffffu  /* A page before its tiles arrive. */
/* Dark reading without wall's palette. */
#define DARK_PAPER 0x1f2023u
#define DARK_INK 0xd8d8d8u
#define RELOAD_DELAY 150 /* Milliseconds after the file changes, for writes in bursts. */
#define FAILED_PAGE 0xff3a3a3au /* A page that can't be shown. */
#define SCROLL_STEP 64          /* Logical pixels per arrow press. */
#define WHEEL_STEP 80           /* Logical pixels per wheel notch. */
#define SCREEN_OVERLAP 0.1      /* Of the window kept on screen by Space. */
#define ACTUAL_SIZE (96.0 / 72) /* Logical pixels per point at 100%. */
#define MIN_ZOOM 0.1            /* Times ACTUAL_SIZE, unless fitting needs less. */
#define MAX_ZOOM 32.0
#define ZOOM_STEP 1.2599210498948732 /* Three steps double. */
#define SMOOTH_ZOOM 200.0       /* Touchpad scroll, in logical pixels, that doubles or halves the zoom. */
#define MAX_REPEATS 8           /* Repeats handled at once after a stall. */
/* The interface: the page counter, the outline, the go-to field. */
#define FONT_SIZE 13.0          /* Logical pixels. */
#define COUNTER_HOLD 1000       /* Milliseconds shown after the last move. */
#define MESSAGE_HOLD 2500
#define FADE 300
#define MATCH_MARK 0x66ffd23fu  /* Search matches over a page. */
#define CURRENT_MARK 0x99ff8c00u
#define SELECTED_MARK 0x553d8bffu /* Selected text. */
#define MIN_SIDEBAR 120.0
#define EDGE_GRAB 4.0           /* Logical pixels either side of the sidebar's edge. */
#define MAX_DEPTH 32            /* Deeper outline entries are left out. */
#define DOUBLE_CLICK 400        /* Milliseconds between the clicks of a double or triple click. */
#define CLICK_SLOP 4.0          /* Logical pixels a click may move and stay a click. */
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
    return a->kind == b->kind && a->page == b->page && a->zoom == b->zoom && a->rect.x0 == b->rect.x0 && a->rect.y0 == b->rect.y0 &&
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

static bool bound_page(fz_context *context, fz_document *document, int index, fz_rect *bounds, char *label,
                       int label_size, char *error, size_t size)
{
    fz_page *page = NULL;
    fz_var(page);
    label[0] = 0;
    fz_try(context) {
        page = fz_load_page(context, document, index);
        *bounds = fz_bound_page(context, page);
        fz_page_label(context, page, label, label_size);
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

/* Bound and label every page (about 3 µs each for a PDF) and pick the most
   common size, which fitting uses so one odd page doesn't set the zoom. A
   page that won't load takes the size of the one before it. */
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
        char message[256], label[64], number[16];
        struct page_info *page = &reader->pages[i];
        if (bound_page(reader->context, reader->document, i, &page->bounds, label, sizeof label, message,
                       sizeof message)) {
            last = page->bounds;
            snprintf(number, sizeof number, "%d", i + 1);
            if (label[0] && strcmp(label, number) != 0 && !(page->label = strdup(label))) {
                free(sizes);
                snprintf(error, size, "out of memory");
                return false;
            }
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

/* The page index of a location, or -1. */
static int location_page(fz_context *context, fz_document *document, fz_location location)
{
    int page = -1;
    fz_var(page);
    fz_try(context) {
        page = fz_page_number_from_location(context, document, location);
    }
    fz_catch(context) {
        fz_report_error(context);
        return -1;
    }
    return page;
}

/* Where a link inside the document goes: a page, and a place on it or NAN.
   Return false when it goes nowhere. */
static bool resolve_link(fz_context *context, fz_document *document, const char *uri, int *page, float *x,
                         float *y)
{
    fz_link_dest destination = fz_make_link_dest_none();
    fz_var(destination);
    fz_try(context) {
        destination = fz_resolve_link_dest(context, document, uri);
    }
    fz_catch(context) {
        fz_report_error(context);
        return false;
    }
    *page = destination.loc.page < 0 ? -1 : location_page(context, document, destination.loc);
    *x = destination.x;
    *y = destination.y;
    return *page >= 0;
}

static void free_links(struct link *links, int count)
{
    for (int i = 0; i < count; ++i)
        free(links[i].uri);
    free(links);
}

/* A page's links, resolved, and the count in *count. NULL when it has none
   or they won't load. */
static struct link *page_links(fz_context *context, fz_document *document, fz_page *page, int index, int *count)
{
    *count = 0;
    fz_link *head = NULL;
    fz_var(head);
    fz_try(context) {
        head = fz_load_links(context, page);
    }
    fz_catch(context) {
        fprintf(stderr, "page: warning: the links of page %d: %s\n", index + 1, fz_caught_message(context));
        fz_report_error(context);
        return NULL;
    }
    int total = 0;
    for (fz_link *link = head; link; link = link->next)
        ++total;
    struct link *links = total ? calloc((size_t)total, sizeof *links) : NULL;
    for (fz_link *link = head; links && link; link = link->next) {
        struct link *out = &links[*count];
        *out = (struct link){ .rect = link->rect, .page = -1, .x = NAN, .y = NAN };
        if (!link->uri || fz_is_empty_rect(link->rect))
            continue;
        if (fz_is_external_link(context, link->uri)) {
            if (!(out->uri = strdup(link->uri)))
                continue;
        } else if (!resolve_link(context, document, link->uri, &out->page, &out->x, &out->y)) {
            /* A relative link to a file, as markdown has: kept to open. */
            if (link->uri[0] == '#' || !(out->uri = strdup(link->uri)))
                continue;
            out->file = true;
        }
        ++*count;
    }
    fz_drop_link(context, head);
    if (links && !*count) {
        free(links);
        links = NULL;
    }
    return links;
}

static fz_outline *load_outline(fz_context *context, fz_document *document)
{
    fz_outline *outline = NULL;
    fz_var(outline);
    fz_try(context) {
        outline = fz_load_outline(context, document);
    }
    fz_catch(context) {
        fprintf(stderr, "page: warning: the outline: %s\n", fz_caught_message(context));
        fz_report_error(context);
        return NULL;
    }
    return outline;
}

/* A title on one line: control characters become spaces. */
static char *clean_title(const char *title)
{
    char *copy = strdup(title ? title : "");
    for (char *c = copy; c && *c; ++c)
        if ((unsigned char)*c < 0x20 || *c == 0x7f)
            *c = ' ';
    return copy;
}

/* Append node and the ones after it, with their children, to the outline. */
static bool add_entries(struct reader *reader, fz_outline *node, int depth, int parent)
{
    fz_context *context = reader->context;
    for (; node; node = node->next) {
        if (!reserve((void **)&reader->outline, &reader->outline_capacity, (size_t)reader->outline_count + 1,
                     sizeof *reader->outline))
            return false;
        int index = reader->outline_count;
        struct entry entry = {
            .title = clean_title(node->title), .depth = depth, .parent = parent, .page = -1, .x = NAN, .y = NAN,
            .open = node->is_open, .children = node->down && depth + 1 < MAX_DEPTH,
        };
        if (!entry.title)
            return false;
        entry.page = location_page(context, reader->document, node->page);
        if (entry.page >= 0) {
            entry.x = node->x;
            entry.y = node->y;
        } else if (node->uri && !fz_is_external_link(context, node->uri)) {
            resolve_link(context, reader->document, node->uri, &entry.page, &entry.x, &entry.y);
        }
        if (entry.page >= reader->page_count)
            entry.page = -1;
        reader->outline[index] = entry;
        ++reader->outline_count;
        if (entry.children && !add_entries(reader, node->down, depth + 1, index))
            return false;
    }
    return true;
}

/* Flatten the document's outline, if it has one. A lone top entry starts
   open. */
static bool read_outline(struct reader *reader)
{
    fz_outline *outline = load_outline(reader->context, reader->document);
    if (!outline)
        return true;
    bool ok = add_entries(reader, outline, 0, -1);
    fz_drop_outline(reader->context, outline);
    if (!ok)
        return false;
    if (reader->outline_count && reader->outline[0].children) {
        bool lone = true;
        for (int i = 1; lone && i < reader->outline_count; ++i)
            lone = reader->outline[i].depth > 0;
        if (lone)
            reader->outline[0].open = true;
    }
    reader->rows = malloc(((size_t)reader->outline_count + 1) * sizeof *reader->rows);
    return reader->rows != NULL;
}

/* Markdown, laid out from mark's HTML. MuPDF supports a subset of CSS. */
static const char markdown_css[] =
    "@page { margin: 0 }"
    "body { margin: 24pt 28pt; font-family: sans-serif; line-height: 1.45 }"
    "h1, h2 { padding-bottom: 3pt; border-bottom: 1pt solid #d8d8d8 }"
    "h1 { font-size: 1.9em } h2 { font-size: 1.45em } h3 { font-size: 1.2em } h4, h5, h6 { font-size: 1em }"
    "h1, h2, h3, h4, h5, h6 { margin: 1.1em 0 0.5em 0 }"
    "p, ul, ol, pre, blockquote, table { margin: 0 0 0.8em 0 }"
    "code { font-family: monospace; font-size: 0.9em; background-color: #f0f0f0 }"
    "pre { font-family: monospace; font-size: 0.9em; background-color: #f0f0f0; padding: 8pt; white-space: pre-wrap }"
    "pre code { background-color: transparent }"
    "blockquote { margin-left: 0; padding-left: 10pt; border-left: 3pt solid #d0d0d0; color: #555555 }"
    "table { border-collapse: collapse } th, td { border: 1pt solid #cccccc; padding: 3pt 6pt }"
    "th { font-weight: bold; background-color: #f4f4f4 }"
    "hr { border: 0; border-top: 1pt solid #cccccc }"
    "a { color: #0550ae; text-decoration: none }"
    "img { max-width: 100% }";

static bool has_extension(const char *path, const char *const *extensions)
{
    const char *dot = strrchr(path, '.');
    if (!dot || strchr(dot, '/'))
        return false;
    for (; *extensions; ++extensions)
        if (strcasecmp(dot + 1, *extensions) == 0)
            return true;
    return false;
}

static const char *const markdown_extensions[] = { "md", "markdown", "mdown", "mkd", "mkdn", NULL };

/* Run mark --html on a markdown file and wrap what it prints as a page of
   HTML. NULL with a message when mark can't. */
static unsigned char *run_mark(const char *path, size_t *length, char *error, size_t size)
{
    static const char head[] = "<!DOCTYPE html><html><head><meta charset=\"utf-8\"></head><body>\n";
    static const char tail[] = "</body></html>\n";
    int pipe_fds[2];
    if (pipe2(pipe_fds, O_CLOEXEC) != 0) {
        snprintf(error, size, "%s", strerror(errno));
        return NULL;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
    extern char **environ;
    char *const argv[] = { "mark", "--html", "--anchors", "--", (char *)path, NULL };
    pid_t child;
    /* page ignores SIGCHLD for the detached xdg-open, which would leave
       no status to wait for: on for mark's run. */
    struct sigaction ignored, wait_for = { .sa_handler = SIG_DFL };
    sigaction(SIGCHLD, &wait_for, &ignored);
    int spawned = posix_spawnp(&child, "mark", &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipe_fds[1]);
    if (spawned != 0) {
        sigaction(SIGCHLD, &ignored, NULL);
        close(pipe_fds[0]);
        snprintf(error, size, spawned == ENOENT ? "markdown is shown through mark, which isn't installed"
                                                : "can't run mark: %s", strerror(spawned));
        return NULL;
    }
    size_t used = sizeof head - 1, capacity = 1 << 16;
    unsigned char *html = malloc(capacity);
    bool ok = html != NULL;
    if (ok)
        memcpy(html, head, used);
    for (;;) {
        if (ok && capacity - used < 4096 + sizeof tail) {
            ok = capacity < MAX_STDIN_BYTES && reserve((void **)&html, &capacity, capacity * 2, 1);
        }
        unsigned char scratch[4096];
        ssize_t got = read(pipe_fds[0], ok ? html + used : scratch, ok ? capacity - used - sizeof tail : sizeof scratch);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            break;
        if (ok)
            used += (size_t)got;
    }
    close(pipe_fds[0]);
    int status = 0;
    pid_t waited;
    while ((waited = waitpid(child, &status, 0)) < 0 && errno == EINTR)
        ;
    sigaction(SIGCHLD, &ignored, NULL);
    if (waited < 0)
        status = 1 << 8; /* Unknown: as a failure. */
    if (!ok) {
        free(html);
        snprintf(error, size, "out of memory");
        return NULL;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        free(html);
        snprintf(error, size, "mark couldn't show it");
        return NULL;
    }
    memcpy(html + used, tail, sizeof tail - 1);
    *length = used + sizeof tail - 1;
    return html;
}

/* Open a document from memory as type magic, with dir (or NULL) to find
   the images and other files it refers to. */
static fz_document *open_typed(fz_context *context, const unsigned char *data, size_t length, const char *path,
                               const char *magic, const char *dir, char *error, size_t size)
{
    fz_stream *stream = NULL;
    fz_archive *archive = NULL;
    fz_document *document = NULL;
    fz_var(stream);
    fz_var(archive);
    fz_var(document);
    fz_try(context) {
        stream = data ? fz_open_memory(context, data, length) : fz_open_file(context, path);
        if (dir)
            archive = fz_open_directory(context, dir);
        document = fz_open_document_with_stream_and_dir(context, magic, stream, archive);
    }
    fz_always(context) {
        fz_drop_stream(context, stream);
        fz_drop_archive(context, archive);
    }
    fz_catch(context) {
        caught(context, error, size);
        return NULL;
    }
    return document;
}

static bool layout(fz_context *context, fz_document *document, float width, float height, char *error,
                   size_t size)
{
    fz_try(context) {
        fz_layout_document(context, document, width, height, LAYOUT_EM);
    }
    fz_catch(context) {
        caught(context, error, size);
        return false;
    }
    return true;
}

/* Where a page's content ends, or NAN when it can't be told. */
static float content_bottom(fz_context *context, fz_document *document, int index)
{
    fz_page *page = NULL;
    fz_device *device = NULL;
    fz_rect box = fz_empty_rect;
    fz_var(page);
    fz_var(device);
    fz_try(context) {
        page = fz_load_page(context, document, index);
        device = fz_new_bbox_device(context, &box);
        fz_run_page(context, page, device, fz_identity, NULL);
        fz_close_device(context, device);
    }
    fz_always(context) {
        fz_drop_device(context, device);
        fz_drop_page(context, page);
    }
    fz_catch(context) {
        fz_report_error(context);
        return NAN;
    }
    return fz_is_empty_rect(box) ? NAN : box.y1;
}

/* Markdown is laid out in pages drawn without gaps between them, which
   keeps rendering and searching a page at a time. The last one ends a
   margin below its content. */
static void trim_sheet(struct reader *reader)
{
    int last = reader->page_count - 1;
    float bottom = content_bottom(reader->context, reader->document, last);
    fz_rect *bounds = &reader->pages[last].bounds;
    if (!isnan(bottom) && bottom + SHEET_MARGIN < bounds->y1)
        bounds->y1 = fmaxf(bottom + SHEET_MARGIN, bounds->y0 + 1);
}

/* Open the document (markdown through mark, ODT by its type, the rest as
   MuPDF finds them), lay it out when it has no pages of its own, count its
   pages, bound and label them and read its outline. Return false with a
   message. */
static bool finish_document(struct reader *reader, char *error, size_t size);

static bool open_document(struct reader *reader, char *error, size_t size)
{
    fz_context *context = reader->context;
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
        char *copy = strdup(reader->path);
        reader->directory = copy ? strdup(dirname(copy)) : NULL;
        free(copy);
        if (!reader->directory) {
            snprintf(error, size, "out of memory");
            return false;
        }
        static const char *const odt[] = { "odt", NULL };
        if (has_extension(reader->path, markdown_extensions)) {
            size_t length;
            reader->stdin_data = run_mark(reader->path, &length, error, size);
            if (!reader->stdin_data)
                return false;
            reader->kind = KIND_SHEET;
            reader->document = open_typed(context, reader->stdin_data, length, NULL, "text/html", reader->directory,
                                          error, size);
        } else if (has_extension(reader->path, odt)) {
            /* MuPDF knows ODT by its type, not its extension. */
            reader->document = open_typed(context, NULL, 0, reader->path, "application/vnd.oasis.opendocument.text",
                                          NULL, error, size);
        } else {
            reader->document = open_path(context, reader->path, error, size);
        }
    }
    if (!reader->document)
        return false;
    if (fz_needs_password(context, reader->document) && !fz_authenticate_password(context, reader->document, "") &&
        !(reader->password && fz_authenticate_password(context, reader->document, reader->password))) {
        reader->locked = true; /* The window asks. */
        return true;
    }
    return finish_document(reader, error, size);
}

/* Style and lay it out, count, bound and label its pages and read its
   outline, once it's open and unlocked. */
static bool finish_document(struct reader *reader, char *error, size_t size)
{
    fz_context *context = reader->context;
    if (reader->kind == KIND_SHEET) {
        fz_try(context) {
            fz_style_document(context, reader->document, 1, markdown_css);
        }
        fz_catch(context) {
            fz_report_error(context);
        }
    }
    if (reader->kind == KIND_FIXED && fz_is_document_reflowable(context, reader->document))
        reader->kind = KIND_PAGED;
    if (reader->kind != KIND_FIXED &&
        !layout(context, reader->document, LAYOUT_WIDTH, LAYOUT_HEIGHT, error, size))
        return false;
    reader->page_count = count_pages(context, reader->document, error, size);
    if (reader->page_count <= 0 || !bound_pages(reader, error, size))
        return false;
    if (reader->kind == KIND_SHEET)
        trim_sheet(reader);
    if (!read_outline(reader)) {
        snprintf(error, size, "out of memory");
        return false;
    }
    return true;
}

/* Worker */

/* Record a page's display list: everything on it, ready to be drawn at any
   zoom without parsing the page again. Its links come with it. */
static fz_display_list *build_list(fz_context *context, fz_document *document, int index, fz_cookie *cookie,
                                   struct link **links, int *link_count, char *error, size_t size)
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
        *links = page_links(context, document, page, index, link_count);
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

/* The slot with the page's display list, from the cache or built and
   cached. NULL with error, or with error empty when the job was cancelled. */
static struct slot *worker_list(struct worker *worker, int page, char *error, size_t size)
{
    int oldest = 0;
    for (int i = 0; i < LIST_SLOTS; ++i) {
        if (worker->lists[i].page == page) {
            worker->lists[i].used = ++worker->tick;
            return &worker->lists[i];
        }
        if (worker->lists[i].used < worker->lists[oldest].used)
            oldest = i;
    }
    struct link *links = NULL;
    int link_count = 0;
    fz_display_list *list = build_list(worker->context, worker->document, page, &worker->cookie, &links,
                                       &link_count, error, size);
    if (aborted(worker)) {
        fz_drop_display_list(worker->context, list); /* Possibly incomplete. */
        free_links(links, link_count);
        error[0] = 0;
        return NULL;
    }
    if (!list)
        return NULL;
    struct slot *slot = &worker->lists[oldest];
    fz_drop_display_list(worker->context, slot->list);
    free_links(slot->links, slot->link_count);
    *slot = (struct slot){ .page = page, .list = list, .links = links, .link_count = link_count,
                           .used = ++worker->tick };
    return slot;
}

/* The first result for a page takes its links along. */
static void attach_links(struct worker *worker, struct slot *slot, struct result *result)
{
    if (worker->links_sent[slot->page])
        return;
    worker->links_sent[slot->page] = true;
    result->has_links = true;
    result->links = slot->links;
    result->link_count = slot->link_count;
    slot->links = NULL;
    slot->link_count = 0;
}

static fz_stext_page *text_from_list(fz_context *context, fz_display_list *list, char *error, size_t size)
{
    fz_stext_page *text = NULL;
    fz_var(text);
    fz_try(context) {
        text = fz_new_stext_page_from_display_list(context, list, NULL);
    }
    fz_catch(context) {
        caught(context, error, size);
        return NULL;
    }
    return text;
}

static fz_stext_page *text_from_page(fz_context *context, fz_document *document, int page, char *error,
                                     size_t size)
{
    fz_stext_page *text = NULL;
    fz_var(text);
    fz_try(context) {
        text = fz_new_stext_page_from_page_number(context, document, page, NULL);
    }
    fz_catch(context) {
        caught(context, error, size);
        return NULL;
    }
    return text;
}

/* A page's text, from its display list when the worker has it (it's the
   same text either way), so as not to push out a list being drawn. */
static fz_stext_page *worker_text(struct worker *worker, int page, char *error, size_t size)
{
    for (int i = 0; i < LIST_SLOTS; ++i)
        if (worker->lists[i].page == page)
            return text_from_list(worker->context, worker->lists[i].list, error, size);
    return text_from_page(worker->context, worker->document, page, error, size);
}

/* Render a tile or extract a page's text. Return false when it was
   cancelled. */
static bool worker_run(struct worker *worker, const struct job *job, struct result *result)
{
    if (job->kind == JOB_TEXT) {
        char error[256] = "";
        result->text = worker_text(worker, job->page, error, sizeof error);
        return true; /* Without text, selecting there does nothing. */
    }
    char error[256] = "";
    struct slot *slot = worker_list(worker, job->page, error, sizeof error);
    if (!slot) {
        if (!error[0])
            return false;
        result->error = strdup(error);
        return true;
    }
    fz_display_list *list = slot->list;
    size_t width = (size_t)(job->rect.x1 - job->rect.x0), height = (size_t)(job->rect.y1 - job->rect.y0);
    uint32_t *pixels = malloc(width * height * sizeof *pixels);
    if (!pixels) {
        result->error = strdup("out of memory");
        attach_links(worker, slot, result);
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
    } else {
        result->pixels = pixels;
    }
    attach_links(worker, slot, result);
    return true;
}

static char *copy_selection(fz_context *context, fz_stext_page *text, fz_point a, fz_point b)
{
    char *copied = NULL;
    fz_var(copied);
    fz_try(context) {
        copied = fz_copy_selection(context, text, a, b, 0);
    }
    fz_catch(context) {
        fz_report_error(context);
        return NULL;
    }
    return copied;
}

/* The text from copy->a to copy->b, pages joined by newlines. */
static char *worker_copy(struct worker *worker, const struct copy *copy)
{
    size_t length = 0, capacity = 1;
    char *all = malloc(capacity);
    if (!all)
        return NULL;
    all[0] = 0;
    for (int page = copy->a.page; page <= copy->b.page; ++page) {
        char error[256];
        fz_stext_page *text = worker_text(worker, page, error, sizeof error);
        if (!text)
            continue;
        fz_rect box = text->mediabox;
        fz_point a = page == copy->a.page ? copy->a.point : fz_make_point(box.x0, box.y0);
        fz_point b = page == copy->b.page ? copy->b.point : fz_make_point(box.x1, box.y1);
        char *part = copy_selection(worker->context, text, a, b);
        fz_drop_stext_page(worker->context, text);
        if (!part)
            continue;
        size_t part_length = strlen(part);
        if (reserve((void **)&all, &capacity, length + part_length + 2, 1)) {
            if (length && all[length - 1] != '\n')
                all[length++] = '\n';
            memcpy(all + length, part, part_length + 1);
            length += part_length;
        }
        fz_free(worker->context, part);
    }
    return all;
}

/* Matches gathered on one page. */
struct hits {
    fz_quad *quads;
    unsigned char *starts;
    size_t count, capacity;
    bool full;
};

#define MAX_PAGE_QUADS 10000 /* More on one page are left out. */

static int add_hit(fz_context *context, void *data, int count, fz_quad *quads)
{
    (void)context;
    struct hits *hits = data;
    if (hits->count + (size_t)count > MAX_PAGE_QUADS)
        return 1;
    size_t capacity = hits->capacity;
    if (!reserve((void **)&hits->quads, &capacity, hits->count + (size_t)count, sizeof *hits->quads)) {
        hits->full = true;
        return 1;
    }
    capacity = hits->capacity;
    if (!reserve((void **)&hits->starts, &capacity, hits->count + (size_t)count, 1)) {
        hits->full = true;
        return 1;
    }
    hits->capacity = capacity;
    for (int i = 0; i < count; ++i) {
        hits->quads[hits->count + (size_t)i] = quads[i];
        hits->starts[hits->count + (size_t)i] = i == 0;
    }
    hits->count += (size_t)count;
    return 0;
}

static void search_page(fz_context *context, fz_document *document, int page, const char *needle,
                        struct hits *hits)
{
    fz_try(context) {
        fz_search_page_number_cb(context, document, page, needle, add_hit, hits);
    }
    fz_catch(context) {
        fz_report_error(context); /* A page that won't load has no matches. */
    }
}

/* Queue a result for the main thread, or drop it. Called under the lock. */
static void push_result(struct worker *worker, struct result *result)
{
    if (!reserve((void **)&worker->results, &worker->result_capacity, worker->result_count + 1,
                 sizeof *worker->results)) {
        free(result->pixels);
        free(result->error);
        free_links(result->links, result->link_count);
        fz_drop_stext_page(worker->context, result->text);
        free(result->quads);
        free(result->starts);
        free(result->copied);
        return;
    }
    worker->results[worker->result_count++] = *result;
    uint64_t one = 1;
    (void)!write(worker->event, &one, sizeof one);
}

/* Rendering and text first, then copies, then a page of the search. */
static void *worker_main(void *data)
{
    struct worker *worker = data;
    pthread_mutex_lock(&worker->lock);
    while (!worker->quit) {
        if (worker->job_count) {
            struct job job = worker->jobs[--worker->job_count];
            worker->busy = true;
            worker->current = job;
            memset(&worker->cookie, 0, sizeof worker->cookie);
            pthread_mutex_unlock(&worker->lock);

            struct result result = { .job = job };
            bool done = worker_run(worker, &job, &result);

            pthread_mutex_lock(&worker->lock);
            worker->busy = false;
            if (done)
                push_result(worker, &result);
            else
                free(result.pixels);
        } else if (worker->copy_waiting[0] || worker->copy_waiting[1]) {
            int which = worker->copy_waiting[0] ? 0 : 1;
            struct copy copy = worker->copies[which];
            worker->copy_waiting[which] = false;
            pthread_mutex_unlock(&worker->lock);
            char *copied = worker_copy(worker, &copy);
            pthread_mutex_lock(&worker->lock);
            struct result result = { .job = { .page = -1 }, .copied = copied, .clipboard = copy.clipboard,
                                     .serial = copy.serial };
            if (copied)
                push_result(worker, &result);
        } else if (worker->needle && worker->search_left > 0) {
            char *needle = strdup(worker->needle);
            uint64_t search = worker->search;
            int page = worker->search_next;
            pthread_mutex_unlock(&worker->lock);
            struct hits hits = {0};
            if (needle)
                search_page(worker->context, worker->document, page, needle, &hits);
            free(needle);
            pthread_mutex_lock(&worker->lock);
            if (search != worker->search) {
                free(hits.quads);
                free(hits.starts);
                continue;
            }
            struct result result = { .job = { .page = page }, .search = search, .quads = hits.quads,
                                     .starts = hits.starts, .quad_count = (int)hits.count };
            push_result(worker, &result);
            worker->search_next = (page + 1) % worker->page_count;
            if (--worker->search_left == 0) {
                struct result end = { .job = { .page = -1 }, .search = search };
                push_result(worker, &end);
            }
        } else {
            pthread_cond_wait(&worker->wake, &worker->lock);
        }
    }
    pthread_mutex_unlock(&worker->lock);
    for (int i = 0; i < LIST_SLOTS; ++i) {
        fz_drop_display_list(worker->context, worker->lists[i].list);
        free_links(worker->lists[i].links, worker->lists[i].link_count);
    }
    return NULL;
}

/* Hand the document to a new thread. The main thread doesn't touch the
   document after this. */
static bool worker_start(struct worker *worker, fz_context *context, fz_document *document, int page_count)
{
    worker->links_sent = calloc((size_t)page_count, sizeof *worker->links_sent);
    if (!worker->links_sent)
        return false;
    worker->context = fz_clone_context(context);
    if (!worker->context) {
        free(worker->links_sent);
        return false;
    }
    fz_set_error_callback(worker->context, quiet_error, NULL);
    fz_set_warning_callback(worker->context, print_warning, NULL);
    worker->document = document;
    worker->page_count = page_count;
    for (int i = 0; i < LIST_SLOTS; ++i)
        worker->lists[i].page = -1;
    worker->event = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (worker->event < 0) {
        fz_drop_context(worker->context);
        free(worker->links_sent);
        return false;
    }
    pthread_mutex_init(&worker->lock, NULL);
    pthread_cond_init(&worker->wake, NULL);
    if (pthread_create(&worker->thread, NULL, worker_main, worker) != 0) {
        close(worker->event);
        pthread_mutex_destroy(&worker->lock);
        pthread_cond_destroy(&worker->wake);
        fz_drop_context(worker->context);
        free(worker->links_sent);
        return false;
    }
    worker->started = true;
    return true;
}

static void free_results(fz_context *context, struct result *results, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        free(results[i].pixels);
        free(results[i].error);
        free_links(results[i].links, results[i].link_count);
        fz_drop_stext_page(context, results[i].text);
        free(results[i].quads);
        free(results[i].starts);
        free(results[i].copied);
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
    free(worker->jobs);
    free_results(worker->context, worker->results, worker->result_count);
    fz_drop_context(worker->context);
    free(worker->needle);
    free(worker->results);
    free(worker->links_sent);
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
    else if (fit == FIT_READING)
        zoom = fmin(zoom, ACTUAL_SIZE * window_scale(reader));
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
    int gap = reader->kind == KIND_SHEET ? 0 : reader->gap;
    while (low < high) {
        int middle = low + (high - low + 1) / 2;
        if (reader->tops[middle] - gap <= y)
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
        .file = reader->file,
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
    int gap = (int)lround(reader->config.gap * scale);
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
        /* Markdown's pages join into one sheet. */
        y += box_height(&reader->boxes[i]) + (reader->kind != KIND_SHEET || i == reader->page_count - 1 ? gap : 0);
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
    if (reader->start_page >= 0 && reader->start_exact) {
        reader->start_page = -1;
        reader->start_exact = false;
        apply_anchor(reader, &reader->start_anchor);
    } else if (reader->start_page >= 0) {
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

/* How much of a buffer width wide the sidebar takes, its edge included:
   at most half. */
static int sidebar_pixels(const struct reader *reader, int width)
{
    if (!reader->sidebar)
        return 0;
    double scale = window_scale(reader);
    return (int)lround(fmin(reader->sidebar_width * scale, width / 2.0));
}

/* The layout for the window's current size, beside the sidebar. */
static bool ensure_layout(struct reader *reader)
{
    if (!reader->window.configured)
        return false;
    int width, height;
    desk_window_buffer_size(&reader->window, &width, &height);
    return relayout(reader, width - sidebar_pixels(reader, width), height, NULL);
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
    while (reader->tile_bytes > reader->config.cache_bytes || reader->tile_count > MAX_TILES) {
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

static int clamp_byte(int v)
{
    return v < 0 ? 0 : v > 255 ? 255 : v;
}

/* Dark reading's tint, applied to tiles as they arrive. A pixel's
   brightness goes from ink (black) to paper (white), and its difference
   from grey is kept, so grey text takes the palette's colors while red
   stays red and blue links stay blue. */
static void tint_pixels(const struct reader *reader, uint32_t *pixels, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        uint32_t p = pixels[i];
        int r = (int)(p >> 16) & 0xff, g = (int)(p >> 8) & 0xff, b = (int)p & 0xff;
        int y = (r * 77 + g * 150 + b * 29) >> 8;
        pixels[i] = 0xff000000u | (uint32_t)clamp_byte(reader->tint[0][y] + r - y) << 16 |
                    (uint32_t)clamp_byte(reader->tint[1][y] + g - y) << 8 | (uint32_t)clamp_byte(reader->tint[2][y] + b - y);
    }
}

static void clear_tiles(struct reader *reader)
{
    for (size_t i = 0; i < reader->tile_count; ++i)
        free(reader->tiles[i].pixels);
    reader->tile_count = 0;
    reader->tile_bytes = 0;
}

static void set_page_error(struct reader *reader, int page, char *error)
{
    if (reader->pages[page].error || !error) {
        free(error);
        return;
    }
    reader->pages[page].error = error;
}

/* Text */

/* A page's text, when it's here. */
static fz_stext_page *find_text(struct reader *reader, int page)
{
    for (int i = 0; i < TEXT_SLOTS; ++i)
        if (reader->texts[i].page == page && reader->texts[i].text) {
            reader->texts[i].used = reader->frame;
            return reader->texts[i].text;
        }
    return NULL;
}

/* Keep a page's text in place of the least recently used. */
static void keep_text(struct reader *reader, int page, fz_stext_page *text)
{
    if (!text)
        return;
    int oldest = 0;
    for (int i = 0; i < TEXT_SLOTS; ++i) {
        if (reader->texts[i].page == page) {
            fz_drop_stext_page(reader->context, text);
            return;
        }
        if (reader->texts[i].used < reader->texts[oldest].used)
            oldest = i;
    }
    fz_drop_stext_page(reader->context, reader->texts[oldest].text);
    reader->texts[oldest].page = page;
    reader->texts[oldest].text = text;
    reader->texts[oldest].used = reader->frame;
}

static void found(struct reader *reader, struct result *result);
static void copied(struct reader *reader, struct result *result);

/* Take the worker's finished tiles, texts, matches and copies. */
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
        struct result *result = &results[i];
        if (result->search) {
            found(reader, result);
            continue;
        }
        if (result->copied) {
            copied(reader, result);
            continue;
        }
        if (result->job.kind == JOB_TEXT) {
            keep_text(reader, result->job.page, result->text);
            continue;
        }
        if (results[i].pixels && reader->dark)
            tint_pixels(reader, results[i].pixels, job_bytes(&results[i].job) / 4);
        if (results[i].pixels)
            insert_tile(reader, &results[i].job, results[i].pixels);
        else
            set_page_error(reader, results[i].job.page, results[i].error ? results[i].error : strdup("can't render"));
        if (results[i].pixels)
            free(results[i].error);
        struct page_info *page = &reader->pages[results[i].job.page];
        if (results[i].has_links && !page->links_known) {
            page->links = results[i].links;
            page->link_count = results[i].link_count;
            page->links_known = true;
        } else {
            free_links(results[i].links, results[i].link_count);
        }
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

/* Draw page index with its box's corner at x, y, clipped to width × height
   of pixels, whose rows are stride apart. */
static void paint_page(struct reader *reader, uint32_t *pixels, int stride, int width, int height, int index, int x,
                       int y)
{
    const fz_irect *box = &reader->boxes[index];
    int cx0 = x > 0 ? x : 0, cy0 = y > 0 ? y : 0;
    int cx1 = x + box_width(box) < width ? x + box_width(box) : width;
    int cy1 = y + box_height(box) < height ? y + box_height(box) : height;
    if (cx0 >= cx1 || cy0 >= cy1)
        return;
    if (reader->pages[index].error) {
        fill(pixels, stride, cx0, cy0, cx1, cy1, FAILED_PAGE);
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
        fill(pixels, stride, cx0, cy0, cx1, cy1, reader->dark ? 0xff000000u | reader->paper : PAGE_WHITE);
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
                draw_scaled(pixels, stride, tile, reader->layout_zoom / best, box, x, y, cx0, cy0, cx1, cy1);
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
            copy_tile(pixels, stride, tile, x + key.rect.x0 - box->x0, y + key.rect.y0 - box->y0, cx0, cy0, cx1,
                      cy1);
            tile->used = reader->frame;
        }
    }
}

/* How opaque something shown at since (0 for never) is now: fully for
   hold milliseconds, then fading. */
static double fade_alpha(int64_t since, int hold, int64_t now)
{
    if (!since)
        return 0;
    int64_t age = now - since;
    if (age < hold)
        return 1;
    if (age < hold + FADE)
        return 1 - (double)(age - hold) / FADE;
    return 0;
}

static double counter_alpha(const struct reader *reader, int64_t now)
{
    return fade_alpha(reader->counter_since, COUNTER_HOLD, now);
}

/* The hovered link's target shows without fading. */
static double message_alpha(const struct reader *reader, int64_t now)
{
    return reader->hover_link >= 0 ? 1 : fade_alpha(reader->message_since, MESSAGE_HOLD, now);
}

static uint32_t with_alpha(uint32_t rgb, double alpha)
{
    return (uint32_t)lround(alpha * 255) << 24 | rgb;
}

/* The font at the window's scale; NULL when there is none. */
static DeskFont *ui_font(struct reader *reader)
{
    double scale = window_scale(reader);
    if (reader->font && reader->font_scale != scale) {
        if (desk_font_resize(reader->font, FONT_SIZE * scale) != 0) {
            desk_font_close(reader->font);
            reader->font = NULL;
        }
        reader->font_scale = scale;
    }
    return reader->font;
}

/* Draw text in max pixels, cut short with an ellipsis when it's wider. */
static void draw_fitted(DeskFont *font, DeskCanvas *canvas, int x, int baseline, const char *text, int max,
                        uint32_t color)
{
    size_t length = strlen(text);
    if (desk_text_width(font, text, length) <= max) {
        desk_text_draw(font, canvas, x, baseline, text, length, color);
        return;
    }
    static const char ellipsis[] = "…";
    int room = max - desk_text_width(font, ellipsis, sizeof ellipsis - 1);
    size_t fits = room > 0 ? desk_text_fit(font, text, length, room) : 0;
    x = desk_text_draw(font, canvas, x, baseline, text, fits, color);
    desk_text_draw(font, canvas, x, baseline, ellipsis, sizeof ellipsis - 1, color);
}

/* A page's label, or its number. */
static const char *page_name(const struct reader *reader, int index, char *buffer, size_t size)
{
    if (reader->pages[index].label)
        return reader->pages[index].label;
    snprintf(buffer, size, "%d", index + 1);
    return buffer;
}

/* Text on a panel in a corner of the view (x0..x1 × 0..height), right or
   left aligned. */
static void paint_note(struct reader *reader, DeskCanvas *canvas, int x0, int x1, int height, const char *text,
                       bool right, double alpha)
{
    DeskFont *font = ui_font(reader);
    if (!font)
        return;
    double scale = window_scale(reader);
    DeskFontMetrics metrics = desk_font_metrics(font);
    int pad_x = (int)lround(8 * scale), pad_y = (int)lround(4 * scale), margin = (int)lround(12 * scale);
    int room = x1 - x0 - 2 * margin - 2 * pad_x;
    if (room <= 0)
        return;
    int text_w = desk_text_width(font, text, strlen(text));
    int box_w = (text_w < room ? text_w : room) + 2 * pad_x, box_h = metrics.height + 2 * pad_y;
    int x = right ? x1 - box_w - margin : x0 + margin, y = height - box_h - margin;
    desk_canvas_fill(canvas, x, y, box_w, box_h, with_alpha(reader->colors.panel, alpha * 0.85));
    draw_fitted(font, canvas, x + pad_x, y + pad_y + metrics.ascent, text, room, with_alpha(reader->colors.text, alpha));
}

/* "12 / 340", or "iv (4 / 340)" with labels, in the bottom-right corner. */
static void paint_counter(struct reader *reader, DeskCanvas *canvas, int x0, int x1, int height, double alpha)
{
    char text[128];
    if (reader->pages[reader->current].label)
        snprintf(text, sizeof text, "%s (%d / %d)", reader->pages[reader->current].label, reader->current + 1,
                 reader->page_count);
    else
        snprintf(text, sizeof text, "%d / %d", reader->current + 1, reader->page_count);
    paint_note(reader, canvas, x0, x1, height, text, true, alpha);
}

/* Where a hovered link goes, or the last message, in the bottom-left. */
static void paint_message(struct reader *reader, DeskCanvas *canvas, int x0, int x1, int height, double alpha)
{
    char text[600];
    if (reader->hover_link >= 0) {
        const struct link *link = &reader->pages[reader->hover_page].links[reader->hover_link];
        char number[16];
        if (link->uri)
            snprintf(text, sizeof text, "%s", link->uri);
        else
            snprintf(text, sizeof text, "Page %s", page_name(reader, link->page, number, sizeof number));
    } else {
        snprintf(text, sizeof text, "%s", reader->message);
    }
    paint_note(reader, canvas, x0, x1, height, text, false, alpha);
}

/* Show a note for a while. */
static void say(struct reader *reader, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
static void say(struct reader *reader, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(reader->message, sizeof reader->message, format, arguments);
    va_end(arguments);
    reader->message_since = now_ms();
    desk_window_redraw(&reader->window);
}

/* The outline sidebar */

/* Row sizes, in buffer pixels. */
struct rows {
    int height, top, pad, indent, arrow;
};

static struct rows row_metrics(struct reader *reader, DeskFont *font)
{
    double scale = window_scale(reader);
    return (struct rows){
        .height = desk_font_metrics(font).height + 2 * (int)lround(5 * scale),
        .top = (int)lround(6 * scale),
        .pad = (int)lround(8 * scale),
        .indent = (int)lround(14 * scale),
        .arrow = (int)lround(16 * scale),
    };
}

/* List the entries whose parents are all open. */
static void list_rows(struct reader *reader)
{
    reader->row_count = 0;
    for (int i = 0; i < reader->outline_count; ++i) {
        struct entry *entry = &reader->outline[i];
        const struct entry *parent = entry->parent >= 0 ? &reader->outline[entry->parent] : NULL;
        entry->visible = !parent || (parent->visible && parent->open);
        if (entry->visible)
            reader->rows[reader->row_count++] = i;
    }
}

static int row_of(const struct reader *reader, int entry)
{
    for (int i = 0; i < reader->row_count; ++i)
        if (reader->rows[i] == entry)
            return i;
    return -1;
}

static void clamp_sidebar(struct reader *reader, const struct rows *rows, int height)
{
    double most = fmax(rows->top * 2.0 + (double)reader->row_count * rows->height - height, 0);
    reader->sidebar_scroll = fmin(fmax(reader->sidebar_scroll, 0), most);
}

/* Where an entry points, in document pixels. */
static double entry_y(const struct reader *reader, const struct entry *entry)
{
    const fz_irect *box = &reader->boxes[entry->page];
    double y = isnan(entry->y) ? box->y0 : fmin(fmax(entry->y * reader->layout_zoom, box->y0), box->y1);
    return (double)reader->tops[entry->page] + y - box->y0;
}

/* The row of the section being read: the entry starting last at or above
   a quarter of the way down the view, or its nearest shown parent. */
static int section_row(const struct reader *reader)
{
    double line = reader->scroll_y - offset_y(reader) + reader->layout_height / 4.0;
    int best = -1;
    double best_y = -INFINITY;
    for (int i = 0; i < reader->outline_count; ++i) {
        const struct entry *entry = &reader->outline[i];
        if (entry->page < 0)
            continue;
        double y = entry_y(reader, entry);
        if (y <= line && y >= best_y) {
            best = i;
            best_y = y;
        }
    }
    while (best >= 0 && !reader->outline[best].visible)
        best = reader->outline[best].parent;
    return best >= 0 ? row_of(reader, best) : -1;
}

static void paint_sidebar(struct reader *reader, DeskCanvas *canvas, int width, int height)
{
    desk_canvas_clip(canvas, 0, 0, width - 1, height);
    desk_canvas_fill(canvas, 0, 0, width, height, 0xff000000u | reader->colors.sidebar);
    desk_canvas_clip(canvas, 0, 0, width, height);
    desk_canvas_fill(canvas, width - 1, 0, 1, height, 0xff000000u | reader->colors.divider);
    desk_canvas_clip(canvas, 0, 0, width - 1, height);
    DeskFont *font = ui_font(reader);
    if (!font)
        return;
    struct rows rows = row_metrics(reader, font);
    DeskFontMetrics metrics = desk_font_metrics(font);
    int baseline = (rows.height - metrics.height) / 2 + metrics.ascent;
    if (!reader->outline_count) {
        desk_text_draw(font, canvas, rows.pad, rows.top + baseline, "No outline", 10, 0xff000000u | reader->colors.muted);
        return;
    }
    clamp_sidebar(reader, &rows, height);
    int first = (int)((reader->sidebar_scroll - rows.top) / rows.height);
    for (int row = first > 0 ? first : 0; row < reader->row_count; ++row) {
        int y = rows.top + row * rows.height - (int)lround(reader->sidebar_scroll);
        if (y >= height)
            break;
        const struct entry *entry = &reader->outline[reader->rows[row]];
        if (row == reader->section)
            desk_canvas_fill(canvas, 0, y, width, rows.height, 0xff000000u | reader->colors.section);
        else if (row == reader->hover_row)
            desk_canvas_fill(canvas, 0, y, width, rows.height, 0xff000000u | reader->colors.hover);
        int x = rows.pad + entry->depth * rows.indent;
        uint32_t color = 0xff000000u | (entry->page >= 0 ? reader->colors.text : reader->colors.muted);
        if (entry->children) {
            const char *arrow = entry->open ? "▾" : "▸";
            desk_text_draw(font, canvas, x, y + baseline, arrow, strlen(arrow), 0xff000000u | reader->colors.muted);
        }
        x += rows.arrow;
        int right = width - 1 - rows.pad;
        if (entry->page >= 0) {
            char number[16];
            const char *name = page_name(reader, entry->page, number, sizeof number);
            int name_w = desk_text_width(font, name, strlen(name));
            if (right - name_w - rows.pad > x + rows.arrow) {
                desk_text_draw(font, canvas, right - name_w, y + baseline, name, strlen(name), 0xff000000u | reader->colors.muted);
                right -= name_w + rows.pad;
            }
        }
        if (right > x)
            draw_fitted(font, canvas, x, y + baseline, entry->title, right - x, color);
    }
}

/* The go-to-page field, at the top of the view (x0..x1). */
static void paint_field(struct reader *reader, DeskCanvas *canvas, int x0, int x1)
{
    DeskFont *font = ui_font(reader);
    if (!font)
        return;
    double scale = window_scale(reader);
    DeskFontMetrics metrics = desk_font_metrics(font);
    int pad = (int)lround(8 * scale), margin = (int)lround(12 * scale);
    const char *prompt = reader->asking == ASK_FIND ? "Find" : reader->asking == ASK_PASSWORD ? "Password" : "Go to page";
    char after[64] = "";
    bool wrong = reader->field_error;
    if (reader->asking == ASK_FIND) {
        if (!reader->needle)
            ;
        else if (reader->match_count == 0 && reader->search_done)
            wrong = snprintf(after, sizeof after, "no matches") > 0;
        else if (reader->match_count == 0)
            snprintf(after, sizeof after, "searching\u2026");
        else if (reader->match < 0)
            snprintf(after, sizeof after, "%zu found%s", reader->match_count, reader->search_done ? "" : "\u2026");
        else
            snprintf(after, sizeof after, "%d of %zu%s", reader->match + 1, reader->match_count,
                     reader->search_done ? "" : "\u2026");
    } else if (reader->asking == ASK_PASSWORD) {
        if (reader->field_error)
            snprintf(after, sizeof after, "wrong password");
    } else if (reader->field_error) {
        snprintf(after, sizeof after, "no such page");
    } else {
        snprintf(after, sizeof after, "of %d", reader->page_count);
    }
    /* A password shows as a dot per character. */
    size_t shown_length = reader->field.length, shown_cursor = reader->field.cursor, start, end;
    bool selection = desk_text_selection(&reader->field, &start, &end);
    char *masked = NULL;
    const char *shown = reader->field.text;
    if (reader->asking == ASK_PASSWORD) {
        size_t characters = 0;
        for (size_t i = 0; i < reader->field.length; ++i)
            characters += ((unsigned char)reader->field.text[i] & 0xc0) != 0x80;
        masked = malloc(characters * 3 + 1);
        if (!masked)
            return;
        for (size_t i = 0; i < characters; ++i)
            memcpy(masked + 3 * i, "\u2022", 3);
        masked[characters * 3] = 0;
        size_t *ends[] = { &shown_cursor, &start, &end };
        for (int k = 0; k < 3; ++k) {
            size_t before = 0;
            for (size_t i = 0; i < *ends[k]; ++i)
                before += ((unsigned char)reader->field.text[i] & 0xc0) != 0x80;
            *ends[k] = before * 3;
        }
        shown = masked;
        shown_length = characters * 3;
    }
    int prompt_w = desk_text_width(font, prompt, strlen(prompt));
    int after_w = desk_text_width(font, after, strlen(after));
    int text_w = desk_text_width(font, shown, shown_length);
    int field_w = text_w > (int)lround(80 * scale) ? text_w : (int)lround(80 * scale);
    int box_w = prompt_w + field_w + after_w + 4 * pad, box_h = metrics.height + 2 * pad;
    if (box_w > x1 - x0 - 2 * margin)
        box_w = x1 - x0 - 2 * margin;
    if (box_w <= 0) {
        free(masked);
        return;
    }
    int x = x0 + (x1 - x0 - box_w) / 2, y = margin, baseline = y + pad + metrics.ascent;
    desk_canvas_clip(canvas, x, y, x + box_w, y + box_h);
    desk_canvas_fill(canvas, x, y, box_w, box_h, 0xf0000000u | reader->colors.panel);
    int cx = desk_text_draw(font, canvas, x + pad, baseline, prompt, strlen(prompt), 0xff000000u | reader->colors.muted) + pad;
    /* The entry, its selection and its cursor. */
    desk_canvas_fill(canvas, cx - pad / 2, y + pad / 2, field_w + pad, box_h - pad, 0xff000000u | reader->colors.field);
    if (selection) {
        int sx = cx + desk_text_width(font, shown, start);
        int sw = desk_text_width(font, shown + start, end - start);
        desk_canvas_fill(canvas, sx, y + pad, sw, metrics.height, 0xff000000u | reader->colors.selection);
    }
    desk_text_draw(font, canvas, cx, baseline, shown, shown_length,
                   0xff000000u | (wrong && reader->asking == ASK_PAGE ? reader->colors.wrong : reader->colors.text));
    int cursor_x = cx + desk_text_width(font, shown, shown_cursor);
    free(masked);
    desk_canvas_fill(canvas, cursor_x, y + pad, scale >= 2 ? (int)scale : 1, metrics.height, 0xff000000u | reader->colors.text);
    desk_text_draw(font, canvas, cx + field_w + pad, baseline, after, strlen(after),
                   0xff000000u | (wrong ? reader->colors.wrong : reader->colors.muted));
    desk_canvas_clip(canvas, 0, 0, canvas->width, canvas->height);
}

/* Marks over the pages */

/* The first match on page index or after it. */
static size_t first_match(const struct reader *reader, int index)
{
    size_t low = 0, high = reader->match_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (reader->matches[middle].page < index)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

/* Fill a quad's bounding box on page index, its box's corner at x, y. */
static void mark_quad(const struct reader *reader, DeskCanvas *canvas, int index, int x, int y, fz_quad quad,
                      uint32_t color)
{
    const fz_irect *box = &reader->boxes[index];
    fz_rect rect = fz_rect_from_quad(quad);
    double zoom = reader->layout_zoom;
    int x0 = x + (int)floor(rect.x0 * zoom) - box->x0, x1 = x + (int)ceil(rect.x1 * zoom) - box->x0;
    int y0 = y + (int)floor(rect.y0 * zoom) - box->y0, y1 = y + (int)ceil(rect.y1 * zoom) - box->y0;
    if (x1 > x0 && y1 > y0)
        desk_canvas_fill(canvas, x0, y0, x1 - x0, y1 - y0, color);
}

/* The line at point (or else the nearest), as its number in reading order,
   with its box. -1 when the page has no text. */
static int line_at(fz_stext_page *text, fz_point point, fz_rect *box)
{
    int number = 0, best = -1;
    double best_distance = INFINITY;
    for (fz_stext_block *block = text->first_block; block; block = block->next) {
        if (block->type != FZ_STEXT_BLOCK_TEXT)
            continue;
        for (fz_stext_line *line = block->u.t.first_line; line; line = line->next, ++number) {
            fz_rect r = line->bbox;
            double dx = point.x < r.x0 ? r.x0 - point.x : point.x > r.x1 ? point.x - r.x1 : 0;
            double dy = point.y < r.y0 ? r.y0 - point.y : point.y > r.y1 ? point.y - r.y1 : 0;
            double distance = dx * dx + dy * dy;
            if (distance < best_distance) {
                best_distance = distance;
                best = number;
                *box = r;
                if (distance == 0)
                    return best;
            }
        }
    }
    return best;
}

/* A selection end snapped to the word or line around it: its start and
   end, at the middle of its line, where MuPDF finds them again. Its line
   number for ordering, -1 when the page has no text there. */
static int snap_end(struct reader *reader, const struct spot *spot, fz_point *start, fz_point *end)
{
    *start = *end = spot->point;
    fz_stext_page *text = find_text(reader, spot->page);
    fz_rect box = fz_empty_rect;
    int line = text ? line_at(text, spot->point, &box) : -1;
    if (line < 0)
        return -1;
    fz_snap_selection(reader->context, text, start, end, reader->snap);
    start->y = end->y = (box.y0 + box.y1) / 2;
    return line;
}

/* The selection's ends in reading order, snapped to words or lines: from
   *a to *b. By character, MuPDF orders the ends on a page itself. */
static void selection_ends(struct reader *reader, struct spot *a, struct spot *b)
{
    *a = reader->anchor;
    *b = reader->end;
    if (reader->snap == FZ_SELECT_CHARS) {
        if (a->page > b->page) {
            struct spot t = *a;
            *a = *b;
            *b = t;
        }
        return;
    }
    fz_point anchor_start, anchor_end, end_start, end_end;
    int anchor_line = snap_end(reader, &reader->anchor, &anchor_start, &anchor_end);
    int end_line = snap_end(reader, &reader->end, &end_start, &end_end);
    bool backwards = reader->anchor.page != reader->end.page ? reader->anchor.page > reader->end.page
                     : anchor_line != end_line ? anchor_line > end_line
                                               : reader->anchor.point.x > reader->end.point.x;
    if (backwards) {
        *a = (struct spot){ reader->end.page, end_start };
        *b = (struct spot){ reader->anchor.page, anchor_end };
    } else {
        *a = (struct spot){ reader->anchor.page, anchor_start };
        *b = (struct spot){ reader->end.page, end_end };
    }
}

#define MAX_SELECTION_QUADS 4096

/* Matches and the selection over page index, its box's corner at x, y. */
static void paint_marks(struct reader *reader, DeskCanvas *canvas, int index, int x, int y)
{
    for (size_t i = first_match(reader, index); i < reader->match_count && reader->matches[i].page == index; ++i) {
        const struct match *match = &reader->matches[i];
        uint32_t color = (int)i == reader->match ? CURRENT_MARK : MATCH_MARK;
        for (int q = 0; q < match->count; ++q)
            mark_quad(reader, canvas, index, x, y, reader->quads[match->first + q], color);
    }
    if (!reader->selected)
        return;
    struct spot a, b;
    selection_ends(reader, &a, &b);
    if (index < a.page || index > b.page)
        return;
    fz_stext_page *text = find_text(reader, index);
    if (!text)
        return;
    fz_rect bounds = text->mediabox;
    fz_point from = index == a.page ? a.point : fz_make_point(bounds.x0, bounds.y0);
    fz_point to = index == b.page ? b.point : fz_make_point(bounds.x1, bounds.y1);
    static fz_quad quads[MAX_SELECTION_QUADS];
    int count = fz_highlight_selection(reader->context, text, from, to, quads, MAX_SELECTION_QUADS);
    for (int q = 0; q < count; ++q)
        mark_quad(reader, canvas, index, x, y, quads[q], SELECTED_MARK);
}

/* Ask for the text of the pages from first to last that lack it. */
static void want_text(struct reader *reader, int first, int last)
{
    for (int i = first; i <= last; ++i) {
        if (reader->pages[i].error || find_text(reader, i))
            continue;
        if (!reserve((void **)&reader->wanted, &reader->wanted_capacity, reader->wanted_count + 1,
                     sizeof *reader->wanted))
            return;
        reader->wanted[reader->wanted_count++] = (struct job){ .kind = JOB_TEXT, .page = i };
    }
}

/* Keep the section's row in sight when reading moves it. */
static void follow_section(struct reader *reader, int height)
{
    int section = section_row(reader);
    if (section == reader->section)
        return;
    reader->section = section;
    DeskFont *font = ui_font(reader);
    if (section < 0 || !font)
        return;
    struct rows rows = row_metrics(reader, font);
    double y = rows.top + (double)section * rows.height;
    if (y < reader->sidebar_scroll)
        reader->sidebar_scroll = y - rows.top;
    else if (y + rows.height > reader->sidebar_scroll + height)
        reader->sidebar_scroll = y + rows.height + rows.top - height;
}

/* Around the pages: darker than dark pages, so their edges show. */
static uint32_t surround(const struct reader *reader)
{
    if (!reader->dark || reader->config.background_set)
        return 0xff000000u | reader->colors.background;
    uint32_t c = reader->paper, out = 0xff000000u;
    for (int shift = 0; shift <= 16; shift += 8)
        out |= (((c >> shift) & 0xff) * 6 / 10) << shift;
    return out;
}

/* A locked document: only the password field. */
static void paint_field(struct reader *reader, DeskCanvas *canvas, int x0, int x1);
static void paint_locked(struct reader *reader, uint32_t *pixels, int width, int height)
{
    fill(pixels, width, 0, 0, width, height, (0xff000000u | reader->colors.background));
    DeskCanvas canvas = desk_canvas(pixels, width, height);
    paint_field(reader, &canvas, 0, width);
}

/* The sidebar on the left, the pages beside it, and the field and notes
   over them. */
static void paint(struct reader *reader, uint32_t *pixels, int width, int height)
{
    ++reader->frame;
    int side = sidebar_pixels(reader, width), view = width - side;
    uint32_t *pages = pixels + side;
    fill(pixels, width, side, 0, width, height, surround(reader));
    if (!relayout(reader, view, height, NULL))
        return;
    int64_t scroll_y = llround(reader->scroll_y);
    int scroll_x = (int)lround(reader->scroll_x), offset = offset_y(reader);
    DeskCanvas canvas = desk_canvas(pixels, width, height);
    desk_canvas_clip(&canvas, side, 0, width, height);
    int first = page_at(reader, (double)scroll_y - offset), last = first;
    for (int i = first; i < reader->page_count && reader->tops[i] - scroll_y + offset < height; ++i) {
        int x = page_left(reader, i) - scroll_x, y = (int)(reader->tops[i] - scroll_y + offset);
        paint_page(reader, pages, width, view, height, i, x, y);
        paint_marks(reader, &canvas, i, side + x, y);
        last = i;
    }
    desk_canvas_clip(&canvas, 0, 0, width, height);
    reader->current = page_at(reader, (double)scroll_y - offset + height / 2.0);

    /* What's on screen first, its text, then a screen ahead, then a screen
       behind. */
    double top = (double)scroll_y - offset, left = scroll_x;
    reader->wanted_count = 0;
    want_area(reader, left, top, left + view, top + height);
    if (last - first < TEXT_SLOTS / 2) /* Zoomed far out, the pages would push each other out. */
        want_text(reader, first, last);
    want_area(reader, left, top + height, left + view, top + 2.0 * height);
    want_area(reader, left, top - height, left + view, top);
    submit(reader);

    if (side > 0) {
        follow_section(reader, height);
        paint_sidebar(reader, &canvas, side, height);
        desk_canvas_clip(&canvas, 0, 0, width, height);
    }
    int64_t now = now_ms();
    if (reader->scroll_y != reader->shown_scroll_y || reader->layout_zoom != reader->shown_zoom) {
        reader->counter_since = now;
        reader->shown_scroll_y = reader->scroll_y;
        reader->shown_zoom = reader->layout_zoom;
    }
    /* Markdown's pages are only how MuPDF lays it out: no counter. */
    double alpha = reader->kind == KIND_SHEET ? 0 : counter_alpha(reader, now);
    if (alpha > 0)
        paint_counter(reader, &canvas, side, width, height, alpha);
    else
        reader->counter_since = 0;
    alpha = message_alpha(reader, now);
    if (alpha > 0)
        paint_message(reader, &canvas, side, width, height, alpha);
    else
        reader->message_since = 0;
    if (reader->asking)
        paint_field(reader, &canvas, side, width);
}

static const char *base_name(const char *path)
{
    if (strcmp(path, "-") == 0)
        return "stdin";
    const char *slash = strrchr(path, '/');
    return slash && slash[1] ? slash + 1 : path;
}

/* "name — page N of M — 125%" or "name — page iv (4 of M) — 125%", with
   the page's error after it. */
static void update_title(struct reader *reader)
{
    char title[512];
    if (reader->locked) {
        snprintf(title, sizeof title, "%s — locked", base_name(reader->path));
        desk_window_set_title(&reader->window, title);
        return;
    }
    const char *label = reader->pages[reader->current].label;
    int length = reader->kind == KIND_SHEET
                     ? snprintf(title, sizeof title, "%s — %.0f%%", base_name(reader->path), reader->zoom / ACTUAL_SIZE * 100)
                 : label ? snprintf(title, sizeof title, "%s — page %s (%d of %d) — %.0f%%", base_name(reader->path),
                                  label, reader->current + 1, reader->page_count, reader->zoom / ACTUAL_SIZE * 100)
                       : snprintf(title, sizeof title, "%s — page %d of %d — %.0f%%", base_name(reader->path),
                                  reader->current + 1, reader->page_count, reader->zoom / ACTUAL_SIZE * 100);
    const char *error = reader->pages[reader->current].error;
    if (error && length > 0 && (size_t)length < sizeof title)
        snprintf(title + length, sizeof title - (size_t)length, " — %s", error);
    desk_window_set_title(&reader->window, title);
}

static void update_pointer(struct reader *reader);

/* DeskWindow's draw: paint into a free buffer and commit it. */
static void draw(void *data, DeskWindow *window)
{
    struct reader *reader = data;
    DeskBuffer *buffer = desk_window_buffer(window, WL_SHM_FORMAT_XRGB8888);
    if (!buffer)
        return; /* Both busy: retried after a release. */
    if (reader->locked)
        paint_locked(reader, buffer->pixels, buffer->width, buffer->height);
    else
        paint(reader, buffer->pixels, buffer->width, buffer->height);
    update_title(reader);
    desk_window_commit(window, buffer);
    /* What's under the pointer may have moved or gained links: shown on
       the next frame if so. */
    update_pointer(reader);
    /* While the counter or a note fades, draw every frame. */
    int64_t now = now_ms();
    double counter = counter_alpha(reader, now), message = message_alpha(reader, now);
    if ((counter > 0 && counter < 1) || (message > 0 && message < 1))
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

/* Where the pointer is over, in buffer pixels. */
enum place { OVER_PAGES, OVER_SIDEBAR, OVER_EDGE };

static enum place pointer_place(const struct reader *reader, double *x, double *y)
{
    double units = buffer_units(reader);
    int width, height;
    desk_window_buffer_size(&reader->window, &width, &height);
    int side = sidebar_pixels(reader, width);
    *x = reader->pointer_x * units;
    *y = reader->pointer_y * units;
    if (side > 0 && fabs(*x - side) <= EDGE_GRAB * window_scale(reader))
        return OVER_EDGE;
    if (*x < side)
        return OVER_SIDEBAR;
    *x -= side;
    return OVER_PAGES;
}

/* Around the pointer when it's over the pages, else the view's centre. */
static void zoom_step(struct reader *reader, double factor)
{
    if (!ensure_layout(reader))
        return;
    double x, y;
    if (!reader->pointer_inside || pointer_place(reader, &x, &y) != OVER_PAGES) {
        x = reader->layout_width / 2.0;
        y = reader->layout_height / 2.0;
    }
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

/* History */

static bool same_place(const struct anchor *a, const struct anchor *b)
{
    return a->file == b->file && a->page == b->page && fabs(a->fy - b->fy) < 1e-4 && fabs(a->fx - b->fx) < 1e-4;
}

static void push_place(struct anchor *stack, int *count, const struct anchor *place)
{
    if (*count > 0 && same_place(&stack[*count - 1], place))
        return;
    if (*count == HISTORY) {
        memmove(stack, stack + 1, (HISTORY - 1) * sizeof *stack);
        --*count;
    }
    stack[(*count)++] = *place;
}

/* The place now: the window's top-left corner. */
static struct anchor here(const struct reader *reader)
{
    return anchor_at(reader, 0, 0);
}

/* Before a jump, so Back returns here. */
static void remember(struct reader *reader)
{
    struct anchor place = here(reader);
    push_place(reader->back, &reader->back_count, &place);
    reader->forward_count = 0;
}

enum switched { SWITCHED, SWITCH_FAILED, SWITCH_LOCKED };
static enum switched switch_file(struct reader *reader, int file, const struct anchor *place, const char *fragment);
static const char *base_name(const char *path);

/* Back (direction < 0) or forward across jumps, and across files. */
static void go_back(struct reader *reader, int direction)
{
    if (!ensure_layout(reader))
        return;
    struct anchor *from = direction < 0 ? reader->back : reader->forward;
    struct anchor *to = direction < 0 ? reader->forward : reader->back;
    int *from_count = direction < 0 ? &reader->back_count : &reader->forward_count;
    int *to_count = direction < 0 ? &reader->forward_count : &reader->back_count;
    if (!*from_count) {
        say(reader, direction < 0 ? "Nothing to go back to" : "Nothing to go forward to");
        return;
    }
    struct anchor place = here(reader);
    struct anchor target = from[--*from_count];
    target.x = target.y = 0;
    if (target.file != reader->file) {
        enum switched result = switch_file(reader, target.file, &target, NULL);
        if (result != SWITCHED) {
            if (result == SWITCH_LOCKED)
                say(reader, "%s is locked again: open it from its link", base_name(reader->files[target.file].path));
            return; /* The place is dropped; the next one is tried next time. */
        }
        push_place(to, to_count, &place);
        return;
    }
    push_place(to, to_count, &place);
    apply_anchor(reader, &target);
    desk_window_redraw(&reader->window);
}

/* Jump to a place on page index: x, y in points, or NAN for its top-left.
   The place lands just below the window's top; Back returns. */
static void scroll_to_point(struct reader *reader, int index, double x, double y);
static void jump(struct reader *reader, int index, double x, double y)
{
    if (!ensure_layout(reader) || index < 0 || index >= reader->page_count)
        return;
    remember(reader);
    scroll_to_point(reader, index, x, y);
}

/* Show a place on page index (x, y in points, or NAN) just below the
   window's top. */
static void scroll_to_point(struct reader *reader, int index, double x, double y)
{
    const fz_irect *box = &reader->boxes[index];
    double page_y = isnan(y) ? 0 : fmin(fmax(y * reader->layout_zoom - box->y0, 0), box_height(box));
    reader->scroll_y = (double)reader->tops[index] + page_y + offset_y(reader) - reader->gap;
    if (!isnan(x) && wider_than_window(reader)) {
        double page_x = fmin(fmax(x * reader->layout_zoom - box->x0, 0), box_width(box));
        reader->scroll_x = page_left(reader, index) + page_x - reader->gap;
    }
    clamp_scroll(reader);
    desk_window_redraw(&reader->window);
}

/* Links */

/* Hand a link outside the document to xdg-open: web and mail links only,
   since a file: or other link could start anything. */
static void open_uri(struct reader *reader, const char *uri)
{
    static const char *const schemes[] = { "http://", "https://", "mailto:" };
    bool allowed = false;
    for (size_t i = 0; !allowed && i < sizeof schemes / sizeof *schemes; ++i)
        allowed = strncasecmp(uri, schemes[i], strlen(schemes[i])) == 0;
    if (!allowed) {
        say(reader, "Only web and mail links open: %s", uri);
        return;
    }
    char *const argv[] = { "xdg-open", (char *)uri, NULL };
    int error = desk_spawn(argv, NULL, NULL);
    if (error)
        say(reader, "Can't start xdg-open: %s", strerror(error));
    else
        say(reader, "Opening %s", uri);
}

/* Percent-decode in place. */
static void decode_percent(char *s)
{
    char *out = s;
    for (; *s; ++s) {
        if (s[0] == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = { s[1], s[2], 0 };
            *out++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *out++ = *s;
        }
    }
    *out = 0;
}

static void open_window_for(struct reader *reader, const char *path, const char *uri)
{
    char *const argv[] = { "page", "--", (char *)path, NULL };
    int error = desk_spawn(argv, NULL, NULL);
    if (error)
        say(reader, "Can't start page: %s", strerror(error));
    else
        say(reader, "Opening %s", uri);
}

static int add_file(struct reader *reader, const char *path);

/* A document page shows opens in its place, Back returning (or in another
   window, with new_window or when it's locked); other files only get a
   note, as other link schemes do. */
static void open_file(struct reader *reader, const char *uri, bool new_window)
{
    static const char *const shown[] = { "pdf", "epub", "docx", "odt", "md", "markdown", "mdown", "mkd", "mkdn", NULL };
    char path[PATH_MAX];
    int length = uri[0] == '/' ? snprintf(path, sizeof path, "%s", uri)
                               : snprintf(path, sizeof path, "%s/%s", reader->directory ? reader->directory : ".", uri);
    if (length < 0 || (size_t)length >= sizeof path) {
        say(reader, "The link's path is too long");
        return;
    }
    char fragment[PATH_MAX] = "";
    size_t cut = strcspn(path, "#?");
    if (path[cut] == '#') {
        snprintf(fragment, sizeof fragment, "%s", path + cut);
        fragment[strcspn(fragment, "?")] = 0;
        decode_percent(fragment);
    }
    path[cut] = 0;
    decode_percent(path);
    if (!has_extension(path, shown)) {
        say(reader, "Only documents open: %s", uri);
        return;
    }
    if (access(path, R_OK) != 0) {
        say(reader, "Can't open %s: %s", uri, strerror(errno));
        return;
    }
    if (new_window || strcmp(reader->path, "-") == 0 || !ensure_layout(reader)) {
        open_window_for(reader, path, uri);
        return;
    }
    int file = add_file(reader, path);
    if (file < 0) {
        say(reader, "Out of memory");
        return;
    }
    if (file == reader->file) {
        /* A link to itself: only its fragment moves. */
        int page;
        float x, y;
        if (fragment[0] && resolve_link(reader->context, reader->document, fragment, &page, &x, &y))
            jump(reader, page, x, y);
        return;
    }
    struct anchor place = here(reader);
    enum switched result = switch_file(reader, file, NULL, fragment[0] ? fragment : NULL);
    if (result == SWITCH_LOCKED) {
        open_window_for(reader, path, uri); /* It asks for its password there. */
        return;
    }
    if (result != SWITCHED)
        return;
    push_place(reader->back, &reader->back_count, &place);
    reader->forward_count = 0;
}

static void follow_link(struct reader *reader, const struct link *link, bool new_window)
{
    if (link->file)
        open_file(reader, link->uri, new_window);
    else if (link->uri)
        open_uri(reader, link->uri);
    else
        jump(reader, link->page, link->x, link->y);
}

/* The link at view point x, y (buffer pixels); false when there is none. */
static bool link_at(const struct reader *reader, double x, double y, int *page, int *index)
{
    if (!reader->laid_out || x < 0 || x >= reader->layout_width || y < 0 || y >= reader->layout_height)
        return false;
    double document_y = y + reader->scroll_y - offset_y(reader);
    int p = page_at(reader, document_y);
    const fz_irect *box = &reader->boxes[p];
    double px = (x + reader->scroll_x - page_left(reader, p) + box->x0) / reader->layout_zoom;
    double py = (document_y - (double)reader->tops[p] + box->y0) / reader->layout_zoom;
    const struct page_info *info = &reader->pages[p];
    for (int i = info->link_count; i-- > 0;) {
        const fz_rect *rect = &info->links[i].rect;
        if (px >= rect->x0 && px < rect->x1 && py >= rect->y0 && py < rect->y1) {
            *page = p;
            *index = i;
            return true;
        }
    }
    return false;
}

/* Search */

/* The document point at view point x, y (buffer pixels), on the page
   there. */
static struct spot spot_at(const struct reader *reader, double x, double y)
{
    double document_y = y + reader->scroll_y - offset_y(reader);
    int page = page_at(reader, document_y);
    const fz_irect *box = &reader->boxes[page];
    fz_rect bounds = reader->pages[page].bounds;
    double px = (x + reader->scroll_x - page_left(reader, page) + box->x0) / reader->layout_zoom;
    double py = (document_y - (double)reader->tops[page] + box->y0) / reader->layout_zoom;
    return (struct spot){ page, fz_make_point((float)fmin(fmax(px, bounds.x0), bounds.x1),
                                              (float)fmin(fmax(py, bounds.y0), bounds.y1)) };
}

static fz_rect match_rect(const struct reader *reader, const struct match *match)
{
    fz_rect rect = fz_empty_rect;
    for (int q = 0; q < match->count; ++q)
        rect = fz_union_rect(rect, fz_rect_from_quad(reader->quads[match->first + q]));
    return rect;
}

/* Whether a match starts at or after a spot. */
static bool match_after(const struct reader *reader, const struct match *match, const struct spot *spot)
{
    if (match->page != spot->page)
        return match->page > spot->page;
    return match_rect(reader, match).y0 >= spot->point.y - 1;
}

/* Scroll a match into view, a third of the way down when it's out of it. */
static void show_match(struct reader *reader, int index)
{
    if (!ensure_layout(reader) || index < 0 || (size_t)index >= reader->match_count)
        return;
    reader->match = index;
    const struct match *match = &reader->matches[index];
    const fz_irect *box = &reader->boxes[match->page];
    fz_rect rect = match_rect(reader, match);
    double zoom = reader->layout_zoom, offset = offset_y(reader);
    double y0 = (double)reader->tops[match->page] + rect.y0 * zoom - box->y0 + offset;
    double y1 = (double)reader->tops[match->page] + rect.y1 * zoom - box->y0 + offset;
    if (y0 < reader->scroll_y || y1 > reader->scroll_y + reader->layout_height)
        reader->scroll_y = y0 - reader->layout_height / 3.0;
    double x0 = page_left(reader, match->page) + rect.x0 * zoom - box->x0;
    double x1 = page_left(reader, match->page) + rect.x1 * zoom - box->x0;
    if (x0 < reader->scroll_x || x1 > reader->scroll_x + reader->layout_width)
        reader->scroll_x = x0 - reader->layout_width / 3.0;
    clamp_scroll(reader);
    desk_window_redraw(&reader->window);
}

/* The first match of a search: the first after where it started, Back
   returning there. */
static void first_found(struct reader *reader, int index)
{
    if (!reader->search_remembered) {
        remember(reader);
        reader->search_remembered = true;
    }
    show_match(reader, index);
}

/* Search for needle (NULL or "" for no search), from the view's top on,
   on the worker a page at a time. */
static void start_search(struct reader *reader, const char *needle)
{
    free(reader->needle);
    reader->needle = needle && needle[0] ? strdup(needle) : NULL;
    reader->search_quiet = false;
    reader->match_count = reader->quad_count = 0;
    reader->match = -1;
    reader->search_done = false;
    reader->searched = 0;
    ++reader->search;
    if (ensure_layout(reader))
        reader->search_from = spot_at(reader, 0, 0);
    struct worker *worker = &reader->worker;
    pthread_mutex_lock(&worker->lock);
    free(worker->needle);
    worker->needle = reader->needle ? strdup(reader->needle) : NULL;
    worker->search = reader->search;
    worker->search_next = reader->search_from.page;
    worker->search_left = worker->needle ? reader->page_count : 0;
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
    desk_window_redraw(&reader->window);
}

/* A page searched: its matches go in among the others, in page order. */
static void found(struct reader *reader, struct result *result)
{
    if (result->search != reader->search) {
        free(result->quads);
        free(result->starts);
        return;
    }
    if (result->job.page < 0) {
        reader->search_done = true;
        if (!reader->search_quiet && reader->match < 0 && reader->match_count)
            first_found(reader, 0); /* Only before where it started: wrapped. */
        desk_window_redraw(&reader->window);
        return;
    }
    ++reader->searched;
    int count = 0;
    for (int i = 0; i < result->quad_count; ++i)
        count += i == 0 || result->starts[i];
    if (count && reserve((void **)&reader->quads, &reader->quad_capacity,
                         reader->quad_count + (size_t)result->quad_count, sizeof *reader->quads) &&
        reserve((void **)&reader->matches, &reader->match_capacity, reader->match_count + (size_t)count,
                sizeof *reader->matches)) {
        size_t at = first_match(reader, result->job.page);
        memmove(reader->matches + at + count, reader->matches + at,
                (reader->match_count - at) * sizeof *reader->matches);
        size_t next = at;
        for (int i = 0; i < result->quad_count; ++i) {
            if (i == 0 || result->starts[i])
                reader->matches[next++] = (struct match){ result->job.page, (int)reader->quad_count + i, 0 };
            ++reader->matches[next - 1].count;
        }
        memcpy(reader->quads + reader->quad_count, result->quads, (size_t)result->quad_count * sizeof *reader->quads);
        reader->quad_count += (size_t)result->quad_count;
        reader->match_count += (size_t)count;
        if (reader->match >= (int)at)
            reader->match += count;
        for (size_t i = at; !reader->search_quiet && reader->match < 0 && i < at + (size_t)count; ++i)
            if (match_after(reader, &reader->matches[i], &reader->search_from))
                first_found(reader, (int)i);
    }
    free(result->quads);
    free(result->starts);
    desk_window_redraw(&reader->window);
}

/* To the next (direction > 0) or previous match. */
static void step_match(struct reader *reader, int direction)
{
    if (!reader->needle || !ensure_layout(reader))
        return;
    if (!reader->match_count) {
        if (reader->search_done)
            say(reader, "No matches for \u201c%s\u201d", reader->needle);
        else
            say(reader, "Searching\u2026");
        return;
    }
    int count = (int)reader->match_count;
    if (reader->match < 0) {
        /* From the view's top. */
        struct spot top = spot_at(reader, 0, 0);
        int next = 0;
        while (next < count && !match_after(reader, &reader->matches[next], &top))
            ++next;
        reader->match = direction > 0 ? next % count : (next + count - 1) % count;
    } else {
        reader->match = (reader->match + direction + count) % count;
    }
    show_match(reader, reader->match);
    if (!reader->asking)
        say(reader, "Match %d of %d%s", reader->match + 1, count, reader->search_done ? "" : "\u2026");
}

/* The selection */

static void clear_selection(struct reader *reader)
{
    if (reader->selected)
        desk_window_redraw(&reader->window);
    reader->selected = false;
}

/* Copy the selection to the clipboard or the primary selection, through
   the worker, which has every page's text. */
static void request_copy(struct reader *reader, bool clipboard, uint32_t serial)
{
    if (!reader->selected) {
        if (clipboard)
            say(reader, "Nothing is selected");
        return;
    }
    struct copy copy = { .clipboard = clipboard, .serial = serial };
    selection_ends(reader, &copy.a, &copy.b);
    struct worker *worker = &reader->worker;
    pthread_mutex_lock(&worker->lock);
    worker->copies[clipboard ? 0 : 1] = copy;
    worker->copy_waiting[clipboard ? 0 : 1] = true;
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
}

static void copied(struct reader *reader, struct result *result)
{
    int error = result->clipboard ? desk_clipboard_copy(&reader->clipboard, result->copied, result->serial)
                                  : desk_clipboard_set_primary(&reader->clipboard, result->copied, result->serial);
    if (result->clipboard) {
        size_t characters = 0;
        for (const char *c = result->copied; *c; ++c)
            characters += ((unsigned char)*c & 0xc0) != 0x80;
        if (error == ENOTSUP)
            say(reader, "The compositor has no clipboard to copy to");
        else if (error)
            say(reader, "Can't copy: %s", strerror(error));
        else if (!characters)
            say(reader, "The selection has no text");
        else
            say(reader, "Copied %zu character%s", characters, characters == 1 ? "" : "s");
    }
    free(result->copied);
}

/* The field at the top */

static void ask_page(struct reader *reader)
{
    char number[16];
    if (!desk_text_set(&reader->field, page_name(reader, reader->current, number, sizeof number)))
        return;
    desk_text_select_all(&reader->field);
    reader->asking = ASK_PAGE;
    reader->field_error = false;
    desk_window_redraw(&reader->window);
}

/* The search field, with the last search selected. */
static void ask_find(struct reader *reader)
{
    if (!desk_text_set(&reader->field, reader->needle ? reader->needle : ""))
        return;
    desk_text_select_all(&reader->field);
    reader->asking = ASK_FIND;
    reader->field_error = false;
    reader->search_remembered = false;
    desk_window_redraw(&reader->window);
}

static void stop_asking(struct reader *reader)
{
    reader->asking = ASK_NONE;
    desk_window_redraw(&reader->window);
}

/* The page text names: a label first (so "5" is the page printed 5), then
   a number. -1 for none. */
static int find_page(const struct reader *reader, const char *text)
{
    while (*text == ' ')
        ++text;
    size_t length = strlen(text);
    while (length && text[length - 1] == ' ')
        --length;
    if (!length)
        return -1;
    for (int i = 0; i < reader->page_count; ++i) {
        const char *label = reader->pages[i].label;
        if (label && strlen(label) == length && strncasecmp(label, text, length) == 0)
            return i;
    }
    long number = 0;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9' || number > reader->page_count)
            return -1;
        number = number * 10 + (text[i] - '0');
    }
    return number >= 1 && number <= reader->page_count ? (int)number - 1 : -1;
}

static void submit_field(struct reader *reader)
{
    int index = find_page(reader, reader->field.text);
    if (index < 0) {
        reader->field_error = true;
        desk_window_redraw(&reader->window);
        return;
    }
    stop_asking(reader);
    jump(reader, index, NAN, NAN);
}

/* Remembered places */

#define MAX_PLACES 1000

/* $XDG_STATE_HOME/page/places, or ~/.local/state/page/places. */
static char *places_path(void)
{
    const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    char path[PATH_MAX];
    int length;
    if (state && state[0] == '/')
        length = snprintf(path, sizeof path, "%s/page/places", state);
    else if (home && home[0])
        length = snprintf(path, sizeof path, "%s/.local/state/page/places", home);
    else
        return NULL;
    return length > 0 && (size_t)length < sizeof path ? strdup(path) : NULL;
}

static const char *const fit_names[] = { [FIT_WIDTH] = "width", [FIT_PAGE] = "page", [FIT_READING] = "reading",
                                         [FIT_NONE] = "none" };

static void free_places(struct left *places, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        free(places[i].path);
    free(places);
}

/* One place a line: used, size, mtime, page, fx, fy, fit, zoom and the
   path, tab-separated. Lines that don't parse are skipped. */
static bool read_places(const char *path, struct left **places, size_t *count, size_t *capacity)
{
    *places = NULL;
    *count = *capacity = 0;
    FILE *file = path ? fopen(path, "r") : NULL;
    if (!file)
        return true;
    char *line = NULL;
    size_t line_size = 0;
    ssize_t length;
    bool ok = true;
    while (ok && (length = getline(&line, &line_size, file)) > 0) {
        if (line[length - 1] == '\n')
            line[--length] = 0;
        struct left place = { 0 };
        long long used, size, mtime;
        int page, offset = 0;
        char fit[16];
        if (sscanf(line, "%lld\t%lld\t%lld\t%d\t%lf\t%lf\t%15[a-z]\t%lf\t%n", &used, &size, &mtime, &page, &place.fx,
                   &place.fy, fit, &place.zoom, &offset) != 8 || !offset || line[offset] != '/' || page < 0 ||
            !isfinite(place.fx) || !isfinite(place.fy) || !(place.zoom > 0 && place.zoom <= MAX_ZOOM * ACTUAL_SIZE))
            continue;
        int f = -1;
        for (int i = 0; i < (int)(sizeof fit_names / sizeof *fit_names); ++i)
            if (strcmp(fit, fit_names[i]) == 0)
                f = i;
        if (f < 0)
            continue;
        place = (struct left){ .size = size, .mtime = mtime, .page = page, .fx = place.fx, .fy = place.fy,
                                .fit = (enum fit)f, .zoom = place.zoom, .used = used };
        place.path = strdup(line + offset);
        ok = place.path && reserve((void **)places, capacity, *count + 1, sizeof **places);
        if (ok)
            (*places)[(*count)++] = place;
        else
            free(place.path);
    }
    free(line);
    fclose(file);
    return ok;
}

static struct left *find_place(struct left *places, size_t count, const char *path)
{
    for (size_t i = 0; i < count; ++i)
        if (strcmp(places[i].path, path) == 0)
            return &places[i];
    return NULL;
}

static int newest_first(const void *a, const void *b)
{
    const struct left *x = a, *y = b;
    return (x->used < y->used) - (x->used > y->used);
}

/* Keep where the current file is, for the next time it opens. */
static void remember_place(struct reader *reader)
{
    const char *real = reader->files ? reader->files[reader->file].real : NULL;
    struct stat info;
    if (!reader->config.remember || !real || reader->locked || !reader->laid_out || stat(real, &info) != 0)
        return;
    struct anchor at = anchor_at(reader, 0, 0);
    struct left *place = find_place(reader->places, reader->place_count, real);
    if (!place) {
        char *copy = strdup(real);
        if (!copy || !reserve((void **)&reader->places, &reader->place_capacity, reader->place_count + 1,
                              sizeof *reader->places)) {
            free(copy);
            return;
        }
        place = &reader->places[reader->place_count++];
        *place = (struct left){ .path = copy };
    }
    place->size = info.st_size;
    place->mtime = info.st_mtime;
    place->page = at.page;
    place->fx = at.fx;
    place->fy = at.fy;
    place->fit = reader->fit;
    place->zoom = reader->zoom;
    place->used = time(NULL);
    place->touched = true;
}

/* Write the places this window changed into the file, over what other
   windows wrote meanwhile, newest first. */
static void save_places(struct reader *reader)
{
    bool any = false;
    for (size_t i = 0; i < reader->place_count; ++i)
        any |= reader->places[i].touched;
    char *path = any ? places_path() : NULL;
    if (!path)
        return;
    struct left *places;
    size_t count, capacity;
    bool ok = read_places(path, &places, &count, &capacity);
    for (size_t i = 0; ok && i < reader->place_count; ++i) {
        const struct left *mine = &reader->places[i];
        if (!mine->touched)
            continue;
        struct left *theirs = find_place(places, count, mine->path);
        if (!theirs) {
            ok = reserve((void **)&places, &capacity, count + 1, sizeof *places);
            if (!ok)
                break;
            theirs = &places[count++];
            *theirs = (struct left){ .path = strdup(mine->path) };
            ok = theirs->path != NULL;
        }
        char *keep = theirs->path;
        *theirs = *mine;
        theirs->path = keep;
    }
    if (ok) {
        qsort(places, count, sizeof *places, newest_first);
        char *slash = strrchr(path, '/');
        *slash = 0;
        int error = desk_mkdirs(path, 0700);
        *slash = '/';
        DeskAtomic atomic;
        if (!error)
            error = desk_atomic_open(&atomic, path, 0600);
        if (!error) {
            for (size_t i = 0; i < count && i < MAX_PLACES; ++i) {
                const struct left *p = &places[i];
                if (strchr(p->path, '\n'))
                    continue;
                fprintf(atomic.file, "%lld\t%lld\t%lld\t%d\t%.6f\t%.6f\t%s\t%.6f\t%s\n", (long long)p->used,
                        (long long)p->size, (long long)p->mtime, p->page, p->fx, p->fy, fit_names[p->fit], p->zoom,
                        p->path);
            }
            error = desk_atomic_commit(&atomic, true);
            if (error)
                desk_atomic_abort(&atomic);
        }
        if (error)
            fprintf(stderr, "page: can't save the places in %s: %s\n", path, strerror(error));
        for (size_t i = 0; i < reader->place_count; ++i)
            reader->places[i].touched = false;
    }
    free_places(places, count);
    free(path);
}

/* Where the file at real was left, if it was: the place and zoom when it
   hasn't changed since, else the top of the same page, while it has one.
   Sets start_page, start_exact and start_anchor, and the fit and zoom. */
static bool use_place(struct reader *reader, const char *real)
{
    struct stat info;
    const struct left *place = reader->config.remember && real
                                    ? find_place(reader->places, reader->place_count, real) : NULL;
    if (!place || place->page >= reader->page_count || stat(real, &info) != 0)
        return false;
    reader->start_page = place->page;
    reader->start_exact = info.st_size == place->size && info.st_mtime == place->mtime;
    reader->start_anchor = (struct anchor){ .file = reader->file, .page = place->page, .fx = place->fx,
                                            .fy = place->fy };
    reader->fit = place->fit;
    reader->zoom = place->zoom;
    return true;
}

/* Opening, unlocking and reloading */

/* Pages, outline and text: what a reload replaces. */
static void drop_document(struct reader *reader)
{
    for (int i = 0; reader->pages && i < reader->page_count; ++i) {
        free(reader->pages[i].error);
        free(reader->pages[i].label);
        free_links(reader->pages[i].links, reader->pages[i].link_count);
    }
    free(reader->pages);
    reader->pages = NULL;
    reader->page_count = 0;
    for (int i = 0; i < TEXT_SLOTS; ++i) {
        fz_drop_stext_page(reader->context, reader->texts[i].text);
        reader->texts[i].text = NULL;
        reader->texts[i].page = -1;
    }
    for (int i = 0; i < reader->outline_count; ++i)
        free(reader->outline[i].title);
    free(reader->outline);
    free(reader->rows);
    reader->outline = NULL;
    reader->rows = NULL;
    reader->outline_count = reader->row_count = 0;
    reader->outline_capacity = 0;
    fz_drop_document(reader->context, reader->document);
    reader->document = NULL;
    free(reader->stdin_data);
    free(reader->directory);
    reader->stdin_data = NULL;
    reader->directory = NULL;
}

/* With the document open and unlocked: the fit, the first page, the
   worker and the outline's rows. */
static bool start_reading(struct reader *reader)
{
    reader->fit = reader->kind == KIND_FIXED ? reader->config.fit : FIT_READING;
    reader->zoom = reader->kind == KIND_FIXED && reader->config.fit == FIT_NONE ? reader->config.zoom : ACTUAL_SIZE;
    reader->start_page = reader->open_at > reader->page_count ? reader->page_count - 1 : (int)reader->open_at - 1;
    reader->start_exact = false;
    if (!reader->page_given)
        use_place(reader, reader->files ? reader->files[reader->file].real : NULL);
    if (reader->config.outline && reader->outline_count)
        reader->sidebar = true;
    reader->current = reader->start_page;
    if (!worker_start(&reader->worker, reader->context, reader->document, reader->page_count)) {
        fprintf(stderr, "page: can't start the rendering thread\n");
        return false;
    }
    list_rows(reader);
    return true;
}

static void ask_password(struct reader *reader)
{
    desk_text_set(&reader->field, "");
    reader->asking = ASK_PASSWORD;
    reader->field_error = false;
    desk_window_redraw(&reader->window);
}

static int authenticate(fz_context *context, fz_document *document, const char *password)
{
    int result = 0;
    fz_var(result);
    fz_try(context) {
        result = fz_authenticate_password(context, document, password);
    }
    fz_catch(context) {
        fz_report_error(context);
    }
    return result;
}

static void submit_password(struct reader *reader)
{
    if (!authenticate(reader->context, reader->document, reader->field.text)) {
        reader->field_error = true;
        desk_text_select_all(&reader->field);
        desk_window_redraw(&reader->window);
        return;
    }
    free(reader->password);
    reader->password = strdup(reader->field.text);
    desk_text_set(&reader->field, "");
    reader->asking = ASK_NONE;
    reader->field_error = false;
    reader->locked = false;
    char error[256];
    if (!finish_document(reader, error, sizeof error)) {
        fprintf(stderr, "page: %s: %s\n", base_name(reader->path), error);
        reader->locked = true; /* Nothing to show. */
        reader->running = false;
        return;
    }
    if (!start_reading(reader)) {
        reader->locked = true;
        reader->running = false;
        return;
    }
    desk_window_redraw(&reader->window);
}

/* Whether MuPDF had to repair a PDF to open it, as it does a file cut off
   mid-write. */
static bool repaired(const struct reader *reader)
{
    pdf_document *pdf = pdf_specifics(reader->context, reader->document);
    return pdf && pdf_was_repaired(reader->context, pdf);
}

/* Put fresh's document in place of the reader's, dropping the layout,
   the tiles, the selection and what's under the pointer. */
static bool adopt(struct reader *reader, struct reader *fresh)
{
    worker_stop(&reader->worker);
    reader->worker = (struct worker){ .event = -1 };
    clear_tiles(reader);
    reader->sent_count = reader->wanted_count = 0;
    free(reader->boxes);
    free(reader->tops);
    reader->boxes = NULL;
    reader->tops = NULL;
    reader->laid_out = false;
    drop_document(reader);
    reader->document = fresh->document;
    reader->stdin_data = fresh->stdin_data;
    reader->directory = fresh->directory;
    reader->kind = fresh->kind;
    reader->page_count = fresh->page_count;
    reader->pages = fresh->pages;
    reader->reference_width = fresh->reference_width;
    reader->reference_height = fresh->reference_height;
    reader->outline = fresh->outline;
    reader->outline_count = fresh->outline_count;
    reader->outline_capacity = fresh->outline_capacity;
    reader->rows = fresh->rows;

    int last = reader->page_count - 1;
    reader->selected = reader->selecting = false;
    reader->hover_page = reader->hover_link = reader->press_page = reader->press_link = -1;
    reader->hover_row = reader->section = -1;
    reader->match_count = reader->quad_count = 0;
    reader->match = -1;
    reader->current = reader->current > last ? last : reader->current;

    if (!worker_start(&reader->worker, reader->context, reader->document, reader->page_count)) {
        fprintf(stderr, "page: can't start the rendering thread\n");
        reader->running = false;
        return false;
    }
    list_rows(reader);
    return true;
}

/* Open path the way the reader's own document was opened; false with the
   reason in error. */
static bool open_fresh(struct reader *reader, struct reader *fresh, const char *path, const char *password,
                       char *error, size_t size)
{
    *fresh = (struct reader){ .context = reader->context, .path = path, .password = (char *)password };
    for (int i = 0; i < TEXT_SLOTS; ++i)
        fresh->texts[i].page = -1;
    if (open_document(fresh, error, size))
        return true;
    drop_document(fresh);
    return false;
}

/* Whether a file that's a PDF ends with %%EOF, as a whole one does. One
   cut off mid-write doesn't, and MuPDF 1.28's repair of some cut-off files
   frees memory twice and crashes, so a reload doesn't try it. Other files
   pass. */
static bool pdf_complete(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return true; /* Opening says why. */
    char head[5], tail[1024];
    bool complete = true;
    if (read(fd, head, sizeof head) == (ssize_t)sizeof head && memcmp(head, "%PDF-", 5) == 0) {
        off_t end = lseek(fd, 0, SEEK_END);
        off_t from = end > (off_t)sizeof tail ? end - (off_t)sizeof tail : 0;
        ssize_t length = from >= 0 ? pread(fd, tail, sizeof tail, from) : -1;
        complete = false;
        for (ssize_t i = 0; i + 5 <= length && !complete; ++i)
            complete = memcmp(tail + i, "%%EOF", 5) == 0;
    }
    close(fd);
    return complete;
}

/* Open the file again after it changed and swap it in, keeping the place,
   the zoom and the search. When it can't be opened (half written, or
   gone) the old one stays and a note says why. */
static void reload(struct reader *reader)
{
    reader->reload_at = 0;
    if (reader->locked)
        return;
    struct reader fresh;
    char error[256];
    if (!pdf_complete(reader->path)) {
        say(reader, "Not reloaded: it looks half written");
        return; /* The rest of it is another write, and another reload. */
    }
    bool opened = open_fresh(reader, &fresh, reader->path, reader->password, error, sizeof error);
    if (opened && !fresh.locked && repaired(&fresh) && !repaired(reader)) {
        /* Most likely caught mid-write: the next write brings it. */
        opened = false;
        snprintf(error, sizeof error, "it looks half written");
        drop_document(&fresh);
    }
    if (!opened || fresh.locked) {
        say(reader, "Not reloaded: %s", opened ? "it needs a different password" : error);
        if (opened)
            drop_document(&fresh);
        return;
    }
    bool placed = reader->laid_out;
    struct anchor place = { 0 };
    if (placed) {
        place = anchor_at(reader, reader->layout_width / 2.0, 0);
        place.x = reader->layout_width / 2.0;
    }
    if (!adopt(reader, &fresh))
        return;

    /* This file's places that pointed past the new end go to its last page. */
    int last = reader->page_count - 1;
    for (int i = 0; i < reader->back_count; ++i)
        if (reader->back[i].file == reader->file && reader->back[i].page > last)
            reader->back[i].page = last;
    for (int i = 0; i < reader->forward_count; ++i)
        if (reader->forward[i].file == reader->file && reader->forward[i].page > last)
            reader->forward[i].page = last;
    if (placed) {
        if (place.page > last) {
            place.page = last;
            place.fy = 1;
        }
        relayout(reader, reader->layout_width, reader->layout_height, &place);
    }
    if (reader->needle) {
        char *needle = strdup(reader->needle);
        start_search(reader, needle);
        free(needle);
        reader->search_quiet = true;
    }
    desk_window_redraw(&reader->window);
}

/* The file's place in reader.files, added when it's new; -1 when out of
   memory. */
static int add_file(struct reader *reader, const char *path)
{
    char *real = strcmp(path, "-") == 0 ? NULL : realpath(path, NULL);
    for (int i = 0; real && i < reader->file_count; ++i) {
        if (reader->files[i].real && strcmp(reader->files[i].real, real) == 0) {
            free(real);
            return i;
        }
    }
    char *copy = strdup(path);
    if (!copy || !reserve((void **)&reader->files, &reader->file_capacity, (size_t)reader->file_count + 1,
                          sizeof *reader->files)) {
        free(copy);
        free(real);
        return -1;
    }
    reader->files[reader->file_count] = (struct visited){ .path = copy, .real = real };
    return reader->file_count++;
}

/* Show another file in the window: at place (one of its own), at a link
   fragment in it, or else at its start, in its own fit and zoom. The
   current one's are kept for coming back. SWITCH_LOCKED leaves the
   window as it was: its password is asked in a window of its own. */
static enum switched switch_file(struct reader *reader, int file, const struct anchor *place, const char *fragment)
{
    if (!ensure_layout(reader))
        return SWITCH_FAILED;
    struct visited *to = &reader->files[file];
    struct reader fresh;
    char error[256];
    if (!open_fresh(reader, &fresh, to->path, to->password, error, sizeof error)) {
        say(reader, "Can't open %s: %s", base_name(to->path), error);
        return SWITCH_FAILED;
    }
    if (fresh.locked) {
        drop_document(&fresh);
        return SWITCH_LOCKED;
    }
    remember_place(reader);
    struct visited *from = &reader->files[reader->file];
    from->seen = true;
    from->fit = reader->fit;
    from->zoom = reader->zoom;
    free(from->password);
    from->password = reader->password;
    reader->password = to->password;
    to->password = NULL;

    int width = reader->layout_width, height = reader->layout_height;
    if (reader->asking != ASK_NONE)
        stop_asking(reader);
    start_search(reader, NULL);
    reader->reload_at = 0;
    if (!adopt(reader, &fresh))
        return SWITCH_FAILED;
    reader->file = file;
    reader->path = to->path;
    if (to->seen) {
        reader->fit = to->fit;
        reader->zoom = to->zoom;
    } else {
        reader->fit = reader->kind == KIND_FIXED ? reader->config.fit : FIT_READING;
        reader->zoom = reader->kind == KIND_FIXED && reader->config.fit == FIT_NONE ? reader->config.zoom : ACTUAL_SIZE;
    }
    reader->start_exact = false;
    reader->sidebar_scroll = 0;
    reader->current = 0;

    desk_watch_close(&reader->watch);
    if (!to->real || !desk_watch_open(&reader->watch, to->real))
        reader->watch = (DeskWatch){ .fd = -1 };

    int page = -1;
    float x = NAN, y = NAN;
    if (place) {
        struct anchor target = *place;
        if (target.page >= reader->page_count) {
            target.page = reader->page_count - 1;
            target.fy = 1;
        }
        reader->start_page = -1;
        relayout(reader, width, height, &target);
    } else {
        reader->start_page = 0;
        if (!fragment && !to->seen)
            use_place(reader, to->real);
        relayout(reader, width, height, NULL);
        if (fragment && resolve_link(reader->context, reader->document, fragment, &page, &x, &y))
            scroll_to_point(reader, page, x, y);
    }
    reader->current = top_page(reader);
    save_places(reader);
    desk_window_redraw(&reader->window);
    return SWITCHED;
}

/* Dark reading, in wall's palette when there is one. */
/* a moved amount/256 of the way to b, per channel. */
static uint32_t mix_rgb(uint32_t a, uint32_t b, unsigned amount)
{
    uint32_t out = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        unsigned x = a >> shift & 0xff, y = b >> shift & 0xff;
        out |= ((x * (256 - amount) + y * amount) >> 8) << shift;
    }
    return out;
}

static int luma(uint32_t rgb)
{
    return (int)(((rgb >> 16 & 0xff) * 77 + (rgb >> 8 & 0xff) * 150 + (rgb & 0xff) * 29) >> 8);
}

/* The interface's colors: page's greys, or the palette's with [colors]
   source = palette and a palette from wall. */
static void set_colors(struct reader *reader)
{
    struct colors c = {
        .background = 0x1e1e1e, .panel = 0x2a2a2a, .field = 0x1b1b1b, .text = 0xe6e6e6, .muted = 0x8c8c8c,
        .wrong = 0xff7a7a, .sidebar = 0x232323, .hover = 0x2e2e2e, .section = 0x33445a, .divider = 0x383838,
        .selection = 0x3d5a80, .paper = DARK_PAPER, .ink = DARK_INK,
    };
    if (reader->config.palette && reader->has_palette) {
        const uint32_t *p = reader->palette.rgb;
        uint32_t bg = p[DESK_BACKGROUND], fg = p[DESK_FOREGROUND];
        c = (struct colors){
            /* A light palette's background is darkened, so white pages
               keep their edges. */
            .background = luma(bg) >= 160 ? mix_rgb(bg, 0, 40) : bg,
            .panel = mix_rgb(bg, fg, 24),
            .field = mix_rgb(bg, 0, 40),
            .text = fg,
            .muted = p[DESK_MUTED],
            .wrong = p[DESK_URGENT],
            .sidebar = mix_rgb(bg, fg, 12),
            .hover = mix_rgb(bg, fg, 32),
            .section = mix_rgb(bg, p[DESK_ACCENT], 80),
            .divider = p[DESK_BORDER_INACTIVE],
            .selection = p[DESK_SELECTION_BACKGROUND],
            .paper = bg,
            .ink = fg,
        };
    }
    if (reader->config.background_set)
        c.background = reader->config.background;
    reader->colors = c;
}

/* Dark reading's table, from the colors' paper and ink. */
static void build_tint(struct reader *reader)
{
    reader->paper = reader->colors.paper;
    reader->ink = reader->colors.ink;
    for (int c = 0; c < 3; ++c) {
        int shift = 16 - 8 * c;
        int paper = (int)(reader->paper >> shift) & 0xff, ink = (int)(reader->ink >> shift) & 0xff;
        for (int v = 0; v < 256; ++v)
            reader->tint[c][v] = (uint8_t)(ink + ((paper - ink) * v + (paper >= ink ? 127 : -127)) / 255);
    }
}

static void set_dark(struct reader *reader, bool dark)
{
    reader->dark = dark;
    if (dark)
        build_tint(reader);
    clear_tiles(reader);
    desk_window_redraw(&reader->window);
}

static void toggle_dark(struct reader *reader)
{
    set_dark(reader, !reader->dark);
}

/* Whether [view] dark = follow means dark now: the palette's background
   is dark. */
static bool palette_dark(const struct reader *reader)
{
    return reader->has_palette && luma(reader->palette.rgb[DESK_BACKGROUND]) < 128;
}

static void load_palette(struct reader *reader)
{
    reader->has_palette = reader->palette_path && desk_palette_load(reader->palette_path, &reader->palette) == 0;
}

/* wall wrote a new palette: the interface and dark reading take it. */
static void palette_changed(struct reader *reader)
{
    if (!reader->config.palette && reader->config.dark != DARK_FOLLOW)
        return;
    uint32_t paper = reader->colors.paper, ink = reader->colors.ink;
    load_palette(reader);
    set_colors(reader);
    bool dark = reader->config.dark == DARK_FOLLOW ? palette_dark(reader) : reader->dark;
    if (dark != reader->dark || (dark && (paper != reader->colors.paper || ink != reader->colors.ink)))
        set_dark(reader, dark);
    else
        desk_window_redraw(&reader->window);
}

/* A key for the field. Return whether it repeats; *used false lets the
   key through to the pages (Page Down and the like). */
static bool field_key(struct reader *reader, xkb_keysym_t sym, const char *utf8, bool *used)
{
    *used = true;
    switch (sym) {
    case XKB_KEY_Escape:
        if (reader->locked)
            reader->running = false;
        else
            stop_asking(reader);
        return false;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        if (reader->asking == ASK_PASSWORD)
            submit_password(reader);
        else if (reader->asking == ASK_PAGE)
            submit_field(reader);
        else if (!reader->field.length)
            stop_asking(reader);
        else
            step_match(reader, desk_keyboard_mods(&reader->keyboard) & DESK_MOD_SHIFT ? -1 : 1);
        return reader->asking == ASK_FIND;
    default:
        break;
    }
    int done = desk_text_key(&reader->field, sym, desk_keyboard_mods(&reader->keyboard), utf8);
    if (done == DESK_TEXT_IGNORED) {
        *used = false;
        return false;
    }
    if (done == DESK_TEXT_CHANGED) {
        reader->field_error = false;
        if (reader->asking == ASK_FIND)
            start_search(reader, reader->field.text);
    }
    desk_window_redraw(&reader->window);
    return true;
}

/* The sidebar */

static void toggle_sidebar(struct reader *reader)
{
    reader->sidebar = !reader->sidebar;
    reader->hover_row = -1;
    reader->section = -1; /* Found and followed on the next paint. */
    ensure_layout(reader);
    desk_window_redraw(&reader->window);
}

/* Open or close an entry's children, keeping the rows above still. */
static void fold(struct reader *reader, int entry)
{
    reader->outline[entry].open = !reader->outline[entry].open;
    list_rows(reader);
    if (reader->laid_out)
        reader->section = section_row(reader);
    desk_window_redraw(&reader->window);
}

/* Sidebar point x, y in buffer pixels: the row there, or -1. */
static int sidebar_row(struct reader *reader, double y)
{
    DeskFont *font = ui_font(reader);
    if (!font)
        return -1;
    struct rows rows = row_metrics(reader, font);
    double offset = y + reader->sidebar_scroll - rows.top;
    if (offset < 0)
        return -1;
    int row = (int)(offset / rows.height);
    return row < reader->row_count ? row : -1;
}

/* A click in the sidebar: the arrow folds, the rest goes there. */
static void sidebar_click(struct reader *reader, double x, double y)
{
    int row = sidebar_row(reader, y);
    if (row < 0)
        return;
    int index = reader->rows[row];
    const struct entry *entry = &reader->outline[index];
    struct rows rows = row_metrics(reader, ui_font(reader));
    int arrow = rows.pad + entry->depth * rows.indent;
    if (entry->children && (x < arrow + rows.arrow || entry->page < 0))
        fold(reader, index);
    else if (entry->page >= 0)
        jump(reader, entry->page, entry->x, entry->y);
}

static void scroll_sidebar(struct reader *reader, double dy)
{
    DeskFont *font = ui_font(reader);
    if (!font)
        return;
    int width, height;
    desk_window_buffer_size(&reader->window, &width, &height);
    struct rows rows = row_metrics(reader, font);
    reader->sidebar_scroll += dy;
    clamp_sidebar(reader, &rows, height);
    desk_window_redraw(&reader->window);
}

/* Handle a key press. Return whether holding it should repeat. */
static bool key_action(struct reader *reader, xkb_keysym_t sym)
{
    if (!ensure_layout(reader))
        return false;
    unsigned mods = desk_keyboard_mods(&reader->keyboard);
    bool shift = mods & DESK_MOD_SHIFT;
    double scale = window_scale(reader);
    double step = SCROLL_STEP * scale;
    if (mods & DESK_MOD_ALT && (sym == XKB_KEY_Left || sym == XKB_KEY_Right)) {
        go_back(reader, sym == XKB_KEY_Left ? -1 : 1);
        return false;
    }
    if (mods & DESK_MOD_CTRL) {
        switch (sym) {
        case XKB_KEY_g:
        case XKB_KEY_G:
            ask_page(reader);
            return false;
        case XKB_KEY_f:
        case XKB_KEY_F:
            ask_find(reader);
            return false;
        case XKB_KEY_c:
        case XKB_KEY_C:
            request_copy(reader, true, reader->key_serial);
            return false;
        default:
            break;
        }
    }
    switch (sym) {
    case XKB_KEY_q:
        reader->running = false;
        return false;
    case XKB_KEY_Escape:
        /* The selection goes first, then the search, then the window. */
        if (reader->selected)
            clear_selection(reader);
        else if (reader->needle)
            start_search(reader, NULL);
        else
            reader->running = false;
        return false;
    case XKB_KEY_slash:
    case XKB_KEY_KP_Divide:
        ask_find(reader);
        return false;
    case XKB_KEY_n:
        step_match(reader, 1);
        return true;
    case XKB_KEY_N:
        step_match(reader, -1);
        return true;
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
        remember(reader);
        scroll_to(reader, 0);
        return false;
    case XKB_KEY_End:
    case XKB_KEY_KP_End:
        remember(reader);
        scroll_to(reader, (double)reader->document_height);
        return false;
    case XKB_KEY_g:
        ask_page(reader);
        return false;
    case XKB_KEY_F9:
    case XKB_KEY_o:
        toggle_sidebar(reader);
        return false;
    case XKB_KEY_BackSpace:
        go_back(reader, -1);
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
    case XKB_KEY_i:
        toggle_dark(reader);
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

/* A key by evdev code: to the field while it's open, else an action.
   Return whether holding it should repeat. */
static bool key_press(struct reader *reader, uint32_t key)
{
    xkb_keysym_t sym = desk_keyboard_sym(&reader->keyboard, key);
    if (reader->asking) {
        char utf8[16];
        int length = xkb_state_key_get_utf8(reader->keyboard.state, key + 8, utf8, sizeof utf8);
        bool used;
        bool repeats = field_key(reader, sym, length > 0 && (unsigned char)utf8[0] >= 0x20 ? utf8 : NULL, &used);
        if (used || reader->locked)
            return repeats;
    }
    if (reader->locked)
        return false;
    return key_action(reader, sym);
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
    *width = (int)lround((*height - 2 * reader->config.gap) * aspect) + 2 * reader->config.gap;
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
    (void)time;
    struct reader *reader = data;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
        desk_repeat_release(&reader->repeat, key);
        return;
    }
    reader->key_serial = serial;
    if (!reader->keyboard.state)
        return;
    bool repeats = key_press(reader, key);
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
    if (reader->cursor_shape && reader->cursor != (int)shape)
        wp_cursor_shape_device_v1_set_shape(reader->cursor_shape, reader->pointer_serial, shape);
    reader->cursor = (int)shape;
}

/* Whether view point x, y (buffer pixels) is on a page, not between. */
static bool over_page(const struct reader *reader, double x, double y)
{
    if (!reader->laid_out)
        return false;
    double document_y = y + reader->scroll_y - offset_y(reader);
    int page = page_at(reader, document_y);
    double left = page_left(reader, page) - reader->scroll_x, top = (double)reader->tops[page];
    const fz_irect *box = &reader->boxes[page];
    return x >= left && x < left + box_width(box) && document_y >= top && document_y < top + box_height(box);
}

/* Move the selection's end to the pointer. */
static void select_to_pointer(struct reader *reader)
{
    if (!ensure_layout(reader))
        return;
    int width, height;
    desk_window_buffer_size(&reader->window, &width, &height);
    double units = buffer_units(reader);
    double x = reader->pointer_x * units - sidebar_pixels(reader, width), y = reader->pointer_y * units;
    reader->end = spot_at(reader, x, y);
    desk_window_redraw(&reader->window);
}

/* Find what's under the pointer and show it: the cursor, a hovered row or
   a link's target. */
static void update_pointer(struct reader *reader)
{
    if (!reader->pointer_inside)
        return;
    if (reader->locked) {
        set_cursor(reader, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
        return;
    }
    double x, y;
    enum place place = pointer_place(reader, &x, &y);
    int page = -1, link = -1, row = -1;
    if (reader->dragging) {
        set_cursor(reader, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING);
    } else if (reader->resizing || place == OVER_EDGE) {
        set_cursor(reader, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE);
    } else if (place == OVER_SIDEBAR) {
        row = sidebar_row(reader, y);
        set_cursor(reader, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    } else if (reader->selecting && reader->moved) {
        set_cursor(reader, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
    } else if (link_at(reader, x, y, &page, &link)) {
        set_cursor(reader, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER);
    } else {
        set_cursor(reader, over_page(reader, x, y) ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT
                                                   : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    }
    if (row != reader->hover_row || page != reader->hover_page || link != reader->hover_link) {
        reader->hover_row = row;
        reader->hover_page = page;
        reader->hover_link = link;
        desk_window_redraw(&reader->window);
    }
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
    reader->cursor = -1;
    update_pointer(reader);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface)
{
    (void)pointer;
    (void)serial;
    (void)surface;
    struct reader *reader = data;
    reader->pointer_inside = false;
    reader->dragging = false;
    reader->resizing = false;
    reader->press_link = -1;
    if (reader->hover_row >= 0 || reader->hover_link >= 0) {
        reader->hover_row = reader->hover_link = reader->hover_page = -1;
        desk_window_redraw(&reader->window);
    }
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    (void)time;
    struct reader *reader = data;
    double new_x = wl_fixed_to_double(x), new_y = wl_fixed_to_double(y);
    if (reader->locked)
        return;
    if (reader->dragging) {
        double units = buffer_units(reader);
        /* The document follows the pointer. */
        scroll_by(reader, (reader->pointer_x - new_x) * units, (reader->pointer_y - new_y) * units);
    }
    reader->pointer_x = new_x;
    reader->pointer_y = new_y;
    if (reader->resizing) {
        double most = reader->window.width / 2.0;
        reader->sidebar_width = fmax(fmin(new_x, most), fmin(MIN_SIDEBAR, most));
        ensure_layout(reader);
        desk_window_redraw(&reader->window);
    }
    if (reader->selecting) {
        if (!reader->moved && hypot(new_x - reader->press_x, new_y - reader->press_y) > CLICK_SLOP) {
            reader->moved = true;
            reader->selected = true;
            reader->press_link = -1;
        }
        if (reader->moved)
            select_to_pointer(reader);
    }
    update_pointer(reader);
}

/* The left button down over the pages: a link pressed, or the start of a
   selection: by character, or a word or line on a double or triple
   click. */
static void press_pages(struct reader *reader, double x, double y, uint32_t time)
{
    bool again = reader->clicks > 0 && time - reader->click_time < DOUBLE_CLICK &&
                 hypot(reader->pointer_x - reader->press_x, reader->pointer_y - reader->press_y) <= CLICK_SLOP;
    reader->clicks = again && reader->clicks < 3 ? reader->clicks + 1 : 1;
    reader->click_time = time;
    reader->press_x = reader->pointer_x;
    reader->press_y = reader->pointer_y;
    reader->selecting = true;
    reader->anchor = reader->end = spot_at(reader, x, y);
    if (reader->clicks == 1) {
        reader->moved = false;
        reader->snap = FZ_SELECT_CHARS;
        if (!link_at(reader, x, y, &reader->press_page, &reader->press_link))
            reader->press_link = -1;
        return;
    }
    reader->moved = true;
    reader->selected = true;
    reader->snap = reader->clicks == 2 ? FZ_SELECT_WORDS : FZ_SELECT_LINES;
    reader->press_link = -1;
    desk_window_redraw(&reader->window);
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time,
                           uint32_t button, uint32_t state)
{
    (void)pointer;
    struct reader *reader = data;
    bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
    reader->button_serial = serial;
    if (reader->locked)
        return;
    if (button == BTN_MIDDLE) {
        reader->dragging = pressed;
        update_pointer(reader);
        return;
    }
    if (!ensure_layout(reader))
        return;
    double x, y;
    enum place place = pointer_place(reader, &x, &y);
    if (button == BTN_LEFT && !pressed) {
        int page, link;
        if (reader->selecting) {
            reader->selecting = false;
            if (reader->moved)
                request_copy(reader, false, serial); /* The primary selection. */
            else
                clear_selection(reader);
        }
        if (reader->press_link >= 0 && place == OVER_PAGES && link_at(reader, x, y, &page, &link) &&
            page == reader->press_page && link == reader->press_link)
            follow_link(reader, &reader->pages[page].links[link],
                        desk_keyboard_mods(&reader->keyboard) & DESK_MOD_CTRL);
        reader->press_link = -1;
        reader->resizing = false;
        update_pointer(reader);
        return;
    }
    if (!pressed)
        return;
    if (button == BTN_LEFT) {
        if (place == OVER_EDGE)
            reader->resizing = true;
        else if (place == OVER_SIDEBAR)
            sidebar_click(reader, x, y);
        else
            press_pages(reader, x, y, time);
        update_pointer(reader);
    } else if (button == BTN_SIDE || button == BTN_BACK) {
        go_back(reader, -1);
    } else if (button == BTN_EXTRA || button == BTN_FORWARD) {
        go_back(reader, 1);
    }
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
    if (reader->locked) {
        reader->axis_x = reader->axis_y = 0;
        reader->axis_x120 = reader->axis_y120 = 0;
        reader->axis_wheel = false;
        return;
    }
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
    double x, y;
    enum place place = pointer_place(reader, &x, &y);
    if (place != OVER_PAGES) {
        scroll_sidebar(reader, dy * units);
    } else if (mods & DESK_MOD_CTRL) {
        double factor = wheel ? pow(ZOOM_STEP, -dy / WHEEL_STEP) : pow(2, -dy / SMOOTH_ZOOM);
        zoom_at(reader, reader->zoom * factor, x, y);
    } else {
        if (mods & DESK_MOD_SHIFT && dx == 0) {
            dx = dy;
            dy = 0;
        }
        scroll_by(reader, dx * units, dy * units);
        if (reader->selecting && reader->moved)
            select_to_pointer(reader);
    }
    update_pointer(reader);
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
    if (desk_globals_bind(&reader->globals, registry, name, interface, version) ||
        desk_clipboard_bind(&reader->clipboard, registry, name, interface, version)) {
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
    desk_clipboard_seat(&reader->clipboard, reader->seat);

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
    desk_clipboard_finish(&reader->clipboard);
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
        if (reader->reload_at) {
            int wait = reader->reload_at > now ? (int)(reader->reload_at - now) + 1 : 0;
            if (timeout < 0 || wait < timeout)
                timeout = wait;
        }
        struct pollfd fds[5] = {
            { .fd = wl_display_get_fd(display), .events = POLLIN },
            { .fd = reader->repeat.fd, .events = POLLIN },
            { .fd = reader->worker.event, .events = POLLIN },
            { .fd = reader->watch.fd, .events = POLLIN },
            { .fd = reader->palette_watch.fd, .events = POLLIN },
        };
        int ready = poll(fds, 5, timeout);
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
                key_press(reader, reader->repeat.key);
        }
        if (fds[2].revents & POLLIN)
            take_results(reader);
        if (fds[3].revents && desk_watch_changed(&reader->watch, fds[3].revents))
            reader->reload_at = now_ms() + RELOAD_DELAY;
        if (reader->reload_at && now_ms() >= reader->reload_at)
            reload(reader);
        if (fds[4].revents && desk_watch_changed(&reader->palette_watch, fds[4].revents))
            palette_changed(reader);
        if (ready == 0 && timeout >= 0)
            desk_window_redraw(&reader->window);
        /* A buffer may have been released since a skipped draw. */
        desk_window_update(&reader->window);
    }
    return true;
}

/* Configuration */

static const unsigned char default_config[] = {
#include "default-config.h"
};

struct config_parse {
    struct reader *reader;
    const char *label;
};

static void config_problem(struct config_parse *parse, int line, const char *format, ...)
    __attribute__((format(printf, 3, 4)));
static void config_problem(struct config_parse *parse, int line, const char *format, ...)
{
    char text[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    fprintf(stderr, "page: %s:%d: %s\n", parse->label, line, text);
    struct reader *reader = parse->reader;
    if (!reader->config_warning[0]) {
        const char *slash = strrchr(parse->label, '/');
        snprintf(reader->config_warning, sizeof reader->config_warning, "%.40s:%d: %.200s", slash ? slash + 1 : parse->label,
                 line, text);
    }
}

static bool config_number(const char *text, double low, double high, double *out)
{
    char *end;
    errno = 0;
    double value = strtod(text, &end);
    if (errno || end == text || *end || !(value >= low && value <= high))
        return false;
    *out = value;
    return true;
}

static void config_entry(void *data, const char *section, const char *key, const char *value, int line)
{
    struct config_parse *parse = data;
    struct config *config = &parse->reader->config;
    if (!key) {
        config_problem(parse, line, "not a [section] or key = value line");
        return;
    }
    bool known = true, valid = true;
    double number;
    if (strcmp(section, "view") == 0 && strcmp(key, "zoom") == 0) {
        size_t length = strlen(value);
        char percent[32];
        if (strcmp(value, "fit-width") == 0) {
            config->fit = FIT_WIDTH;
        } else if (strcmp(value, "fit-page") == 0) {
            config->fit = FIT_PAGE;
        } else if (length && length < sizeof percent) {
            /* 125 or 125% */
            memcpy(percent, value, length + 1);
            if (percent[length - 1] == '%')
                percent[length - 1] = 0;
            valid = config_number(percent, MIN_ZOOM * 100, MAX_ZOOM * 100, &number);
            if (valid) {
                config->fit = FIT_NONE;
                config->zoom = number / 100 * ACTUAL_SIZE;
            }
        } else {
            valid = false;
        }
    } else if (strcmp(section, "view") == 0 && strcmp(key, "page_gap") == 0) {
        valid = config_number(value, 0, 100, &number) && number == floor(number);
        if (valid)
            config->gap = (int)number;
    } else if (strcmp(section, "view") == 0 && strcmp(key, "dark") == 0) {
        if (strcmp(value, "off") == 0)
            config->dark = DARK_OFF;
        else if (strcmp(value, "on") == 0)
            config->dark = DARK_ON;
        else if (strcmp(value, "follow") == 0)
            config->dark = DARK_FOLLOW;
        else
            valid = false;
    } else if (strcmp(section, "colors") == 0 && strcmp(key, "source") == 0) {
        if (strcmp(value, "palette") == 0)
            config->palette = true;
        else if (strcmp(value, "builtin") == 0)
            config->palette = false;
        else
            valid = false;
    } else if (strcmp(section, "colors") == 0 && strcmp(key, "background") == 0) {
        if (strcmp(value, "auto") == 0)
            config->background_set = false;
        else
            valid = config->background_set = desk_parse_rgb(value, &config->background);
    } else if (strcmp(section, "outline") == 0 && strcmp(key, "show") == 0) {
        valid = desk_parse_bool(value, &config->outline);
    } else if (strcmp(section, "outline") == 0 && strcmp(key, "width") == 0) {
        valid = config_number(value, MIN_SIDEBAR, 2000, &config->outline_width);
    } else if (strcmp(section, "places") == 0 && strcmp(key, "remember") == 0) {
        valid = desk_parse_bool(value, &config->remember);
    } else if (strcmp(section, "render") == 0 && strcmp(key, "cache_mb") == 0) {
        valid = config_number(value, 16, 16384, &number) && number == floor(number);
        if (valid)
            config->cache_bytes = (size_t)number << 20;
    } else {
        known = false;
    }
    if (!known)
        config_problem(parse, line, "unknown key %s in [%s]", key, section);
    else if (!valid)
        config_problem(parse, line, "invalid value for %s, keeping the default", key);
}

/* The built-in defaults, then with user true the user's file, created when
   it's missing so there's always one to edit. Problems are reported and
   the defaults stay. */
static void load_config(struct reader *reader, bool user)
{
    struct config_parse parse = { .reader = reader, .label = "built-in config" };
    desk_ini_parse((const char *)default_config, sizeof default_config, config_entry, &parse);
    if (!user)
        return;
    char *path = desk_config_path("page");
    if (!path)
        return;
    int error = desk_write_default(path, default_config, sizeof default_config);
    if (error == 0) {
        fprintf(stderr, "page: created %s\n", path);
    } else if (error != EEXIST) {
        fprintf(stderr, "page: can't create %s: %s\n", path, strerror(error));
    } else {
        parse.label = path;
        error = desk_ini_load(path, config_entry, &parse);
        if (error != 0 && error != ENOENT)
            fprintf(stderr, "page: can't read %s: %s\n", path, strerror(error));
    }
    free(path);
}

/* Main */

static void usage(FILE *stream)
{
    fputs("Usage: page [-p PAGE] FILE\n"
          "Read a PDF, EPUB, Word (.docx), OpenDocument (.odt) or markdown file.\n"
          "FILE \"-\" reads standard input. Markdown is shown through mark.\n"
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
          "  i                  Dark reading, in the wallpaper's colors\n"
          "  F9, o              Show or hide the outline\n"
          "  g, Ctrl+G          Go to a page, by number or label\n"
          "  Alt+Left/Right     Back, forward across jumps and files (also Backspace, side buttons)\n"
          "  /, Ctrl+F          Find; then Enter, n next and Shift+Enter, N previous\n"
          "  Ctrl+C             Copy the selection\n"
          "  q, Escape          Close (Escape first clears the selection, then the search)\n"
          "\n"
          "Click a link to follow it; web and mail links open with xdg-open, and a\n"
          "document opens in the window (Alt+Left returns; Ctrl+click: a new window). Drag to\n"
          "select text, double-click a word, triple-click a line; the selection is\n"
          "also the primary selection, pasted with a middle click. The document\n"
          "reloads when its file changes, keeping the place, and reopens where it\n"
          "was left. Settings: ~/.config/page/page.conf.\n",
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
    drop_document(reader);
    free(reader->matches);
    free(reader->quads);
    free(reader->needle);
    free(reader->password);
    for (int i = 0; i < reader->file_count; ++i) {
        free(reader->files[i].path);
        free(reader->files[i].real);
        free(reader->files[i].password);
    }
    free(reader->files);
    free_places(reader->places, reader->place_count);
    free(reader->palette_path);
    desk_watch_close(&reader->palette_watch);
    desk_text_free(&reader->field);
    desk_watch_close(&reader->watch);
    fz_drop_context(reader->context);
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
    char error[256];
    if (!register_handlers(reader->context, error, sizeof error)) {
        fprintf(stderr, "page: %s\n", error);
        return false;
    }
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
    bool page_given = false;
    int option;
    while ((option = getopt_long(argc, argv, "p:hv", options, NULL)) != -1) {
        switch (option) {
        case 'p':
            if (!parse_page(optarg, &page)) {
                fprintf(stderr, "page: -p needs a page number from 1, not %s\n", optarg);
                return EXIT_USAGE;
            }
            page_given = true;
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
        .fit = FIT_WIDTH, .zoom = ACTUAL_SIZE, .section = -1, .hover_row = -1,
        .hover_page = -1, .hover_link = -1, .press_page = -1, .press_link = -1, .cursor = -1, .match = -1,
        .open_at = page, .watch = { .fd = -1 }, .palette_watch = { .fd = -1 }, .page_given = page_given,
    };
    load_config(&reader, true);
    reader.sidebar_width = reader.config.outline_width;
    if (reader.config.palette || reader.config.dark == DARK_FOLLOW) {
        reader.palette_path = desk_palette_path();
        load_palette(&reader);
        if (reader.palette_path)
            desk_watch_open(&reader.palette_watch, reader.palette_path);
    }
    set_colors(&reader);
    if (reader.config.dark == DARK_ON || (reader.config.dark == DARK_FOLLOW && palette_dark(&reader))) {
        reader.dark = true;
        build_tint(&reader);
    }
    if (reader.config.remember) {
        char *places = places_path();
        if (!read_places(places, &reader.places, &reader.place_count, &reader.place_capacity))
            fprintf(stderr, "page: out of memory reading the places\n");
        free(places);
    }
    for (int i = 0; i < TEXT_SLOTS; ++i)
        reader.texts[i].page = -1;
    if (!new_context(&reader) || add_file(&reader, argv[optind]) != 0) {
        fprintf(stderr, "page: out of memory\n");
        free_reader(&reader);
        return EXIT_FAILED;
    }
    reader.path = reader.files[0].path;
    int status = EXIT_CLOSED;
    char error[256];
    if (!open_document(&reader, error, sizeof error)) {
        fprintf(stderr, "page: %s: %s\n", strcmp(reader.path, "-") == 0 ? "stdin" : reader.path, error);
        free_reader(&reader);
        return EXIT_FAILED;
    }
    if (reader.locked) {
        /* The window asks; floating, it's a usual page's shape. */
        reader.reference_width = 595;
        reader.reference_height = 842;
        ask_password(&reader);
    } else if (!start_reading(&reader)) {
        free_reader(&reader);
        return EXIT_FAILED;
    }
    if (strcmp(reader.path, "-") != 0 && (!reader.files[0].real || !desk_watch_open(&reader.watch, reader.files[0].real)))
        fprintf(stderr, "page: won't reload when the file changes\n");
    reader.font = desk_font_open("sans-serif", FONT_SIZE, error, sizeof error);
    reader.font_scale = 1;
    if (!reader.font)
        fprintf(stderr, "page: no page counter, outline or go-to field: %s\n", error);
    /* xdg-open runs detached; its exit needn't be waited for. A client
       that stops reading a copy mustn't end page. */
    signal(SIGCHLD, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);

    int repeat_error = desk_repeat_open(&reader.repeat);
    if (repeat_error)
        fprintf(stderr, "page: no key repeat: %s\n", strerror(repeat_error));
    if (!open_window(&reader)) {
        status = EXIT_FAILED;
    } else {
        if (reader.config_warning[0])
            say(&reader, "%s", reader.config_warning);
        if (!run(&reader)) {
            fprintf(stderr, "page: lost the Wayland connection\n");
            status = EXIT_FAILED;
        }
        remember_place(&reader);
        save_places(&reader);
    }
    close_window(&reader);
    desk_repeat_close(&reader.repeat);
    free_reader(&reader);
    return status;
}
