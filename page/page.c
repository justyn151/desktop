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
#include <unistd.h>

#define MAX_STDIN_BYTES ((size_t)1 << 30)
/* A rendered page never takes more than this; a page that would (a long
   scroll of a receipt) is rendered smaller instead. */
#define MAX_PAGE_BYTES ((size_t)256 << 20)
#define BACKGROUND 0xff1e1e1eu
#define FAILED_PAGE 0xff3a3a3au /* Where a page that won't render would be. */
#define GAP 8                   /* Logical pixels of background around the page. */
#define SCROLL_STEP 64          /* Logical pixels per arrow press. */
#define WHEEL_STEP 80           /* Logical pixels per wheel notch. */
#define SCREEN_OVERLAP 0.1      /* Of the window kept on screen by Space. */
#define FLIP_DISTANCE 120       /* Touchpad scrolling past an edge that turns the page. */
#define MAX_REPEATS 8           /* Repeats handled at once after a stall. */
/* A floating window starts this share of the output tall. */
#define INITIAL_SHARE 0.9
#define FALLBACK_HEIGHT 1000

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

/* Open the document and count its pages. Return false with a message. */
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
    return reader->page_count > 0;
}

static void drop_pixmap(struct reader *reader)
{
    fz_drop_pixmap(reader->context, reader->pixmap);
    reader->pixmap = NULL;
    reader->render_failed = false;
}

/* Make index the page on screen. A page that won't load is shown as an
   error in the title, and the others can still be read. */
static void load_page(struct reader *reader, int index)
{
    fz_context *context = reader->context;
    drop_pixmap(reader);
    fz_drop_page(context, reader->page);
    reader->page = NULL;
    reader->index = index;
    reader->error[0] = 0;
    reader->overscroll = 0;
    fz_try(context) {
        reader->page = fz_load_page(context, reader->document, index);
        reader->bounds = fz_bound_page(context, reader->page);
    }
    fz_catch(context) {
        caught(context, reader->error, sizeof reader->error);
        fz_drop_page(context, reader->page);
        reader->page = NULL;
        return;
    }
    if (fz_is_empty_rect(reader->bounds)) {
        snprintf(reader->error, sizeof reader->error, "the page has no size");
        fz_drop_page(context, reader->page);
        reader->page = NULL;
    }
}

/* Layout */

/* Fit the page's width to the window, inside the gap, and work out how far
   it scrolls. Return false when there's no page to lay out. */
static bool page_geometry(const struct reader *reader, int width, int height, struct geometry *geometry)
{
    if (!reader->page)
        return false;
    double scale = desk_window_scale(&reader->window);
    int gap = (int)lround(GAP * scale);
    int room = width - 2 * gap;
    if (room < 1)
        room = 1;
    double page_width = reader->bounds.x1 - reader->bounds.x0;
    double page_height = reader->bounds.y1 - reader->bounds.y0;
    double zoom = room / page_width;
    /* Keep the render within memory, and within MuPDF's int coordinates. */
    double bytes = page_width * zoom * page_height * zoom * 4;
    if (bytes > MAX_PAGE_BYTES)
        zoom *= sqrt(MAX_PAGE_BYTES / bytes);
    fz_irect box = fz_round_rect(fz_transform_rect(reader->bounds, fz_scale((float)zoom, (float)zoom)));
    *geometry = (struct geometry){
        .zoom = zoom,
        .box = box,
        .width = box.x1 - box.x0,
        .height = box.y1 - box.y0,
        .gap = gap,
    };
    if (geometry->width < 1)
        geometry->width = 1;
    if (geometry->height < 1)
        geometry->height = 1;
    geometry->content = geometry->height + 2 * gap;
    geometry->scroll_max = geometry->content > height ? geometry->content - height : 0;
    return true;
}

static bool current_geometry(const struct reader *reader, struct geometry *geometry)
{
    int width, height;
    desk_window_buffer_size(&reader->window, &width, &height);
    return page_geometry(reader, width, height, geometry);
}

/* Rendering */

/* Render the page on screen at zoom into a white, opaque pixmap. */
static void render_page(struct reader *reader, const struct geometry *geometry)
{
    fz_context *context = reader->context;
    drop_pixmap(reader);
    reader->pixmap_index = reader->index;
    reader->pixmap_zoom = geometry->zoom;
    fz_pixmap *pixmap = NULL;
    fz_device *device = NULL;
    fz_var(pixmap);
    fz_var(device);
    fz_try(context) {
        fz_matrix transform = fz_scale((float)geometry->zoom, (float)geometry->zoom);
        pixmap = fz_new_pixmap_with_bbox(context, fz_device_bgr(context), geometry->box, NULL, 1);
        fz_clear_pixmap_with_value(context, pixmap, 0xff);
        device = fz_new_draw_device(context, fz_identity, pixmap);
        fz_run_page(context, reader->page, device, transform, NULL);
        fz_close_device(context, device);
    }
    fz_always(context) {
        fz_drop_device(context, device);
    }
    fz_catch(context) {
        caught(context, reader->error, sizeof reader->error);
        fz_drop_pixmap(context, pixmap);
        reader->render_failed = true;
        return;
    }
    reader->pixmap = pixmap;
}

/* Copy the pixmap to the buffer with its top-left corner at x, y. */
static void copy_pixmap(fz_context *context, fz_pixmap *pixmap, uint32_t *pixels, int width, int height, int x,
                        int y)
{
    int source_width = fz_pixmap_width(context, pixmap);
    int source_height = fz_pixmap_height(context, pixmap);
    ptrdiff_t stride = fz_pixmap_stride(context, pixmap);
    const unsigned char *samples = fz_pixmap_samples(context, pixmap);
    int left = x < 0 ? -x : 0, top = y < 0 ? -y : 0;
    int right = source_width, bottom = source_height;
    if (x + right > width)
        right = width - x;
    if (y + bottom > height)
        bottom = height - y;
    if (left >= right || top >= bottom)
        return;
    for (int row = top; row < bottom; ++row)
        memcpy(pixels + (size_t)(y + row) * width + x + left, samples + row * stride + left * 4,
               (size_t)(right - left) * 4);
}

static void fill(uint32_t *pixels, int width, int height, int x, int y, int w, int h, uint32_t color)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > width ? width : x + w, y1 = y + h > height ? height : y + h;
    for (int row = y0; row < y1; ++row)
        for (int column = x0; column < x1; ++column)
            pixels[(size_t)row * width + column] = color;
}

static void paint(struct reader *reader, uint32_t *pixels, int width, int height)
{
    fill(pixels, width, height, 0, 0, width, height, BACKGROUND);
    struct geometry geometry;
    if (!page_geometry(reader, width, height, &geometry))
        return; /* The title says why. */
    bool current = reader->pixmap_index == reader->index && reader->pixmap_zoom == geometry.zoom;
    if (!current || (!reader->pixmap && !reader->render_failed))
        render_page(reader, &geometry);
    /* Centred across, and down too when the whole page fits. */
    int x = (width - geometry.width) / 2;
    int y = geometry.scroll_max > 0 ? geometry.gap - (int)lround(reader->position * geometry.scroll_max)
                                    : (height - geometry.height) / 2;
    if (reader->pixmap)
        copy_pixmap(reader->context, reader->pixmap, pixels, width, height, x, y);
    else
        fill(pixels, width, height, x, y, geometry.width, geometry.height, FAILED_PAGE);
}

static const char *base_name(const char *path)
{
    if (strcmp(path, "-") == 0)
        return "stdin";
    const char *slash = strrchr(path, '/');
    return slash && slash[1] ? slash + 1 : path;
}

/* "name — page N of M", with the page's error after it. */
static void update_title(struct reader *reader)
{
    char title[512];
    int length = snprintf(title, sizeof title, "%s — page %d of %d", base_name(reader->path), reader->index + 1,
                          reader->page_count);
    if (reader->error[0] && length > 0 && (size_t)length < sizeof title)
        snprintf(title + length, sizeof title - (size_t)length, " — %s", reader->error);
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
}

/* Actions */

enum place { PLACE_TOP, PLACE_BOTTOM };

/* Show page index (clamped), scrolled to its top or bottom. */
static void go_to(struct reader *reader, int index, enum place place)
{
    if (index < 0)
        index = 0;
    if (index >= reader->page_count)
        index = reader->page_count - 1;
    if (index != reader->index || !reader->page)
        load_page(reader, index);
    reader->position = place == PLACE_TOP ? 0 : 1;
    reader->overscroll = 0;
    desk_window_redraw(&reader->window);
}

static bool at_edge(const struct reader *reader, double direction, int scroll_max)
{
    return scroll_max <= 0 || (direction > 0 ? reader->position >= 1 : reader->position <= 0);
}

/* Scroll by distance buffer pixels (down when positive). Scrolling on from
   the page's edge turns the page: at once for keys and wheel notches
   (stepped), after FLIP_DISTANCE logical pixels for a touchpad. */
static void scroll_by(struct reader *reader, double distance, bool stepped)
{
    if (distance == 0)
        return;
    struct geometry geometry;
    if (!current_geometry(reader, &geometry)) {
        /* No page to scroll: just turn. */
        if (stepped)
            go_to(reader, reader->index + (distance > 0 ? 1 : -1), distance > 0 ? PLACE_TOP : PLACE_BOTTOM);
        return;
    }
    if (at_edge(reader, distance, geometry.scroll_max)) {
        bool forward = distance > 0;
        if ((forward && reader->index + 1 >= reader->page_count) || (!forward && reader->index == 0))
            return;
        if (!stepped) {
            if ((reader->overscroll > 0) != forward)
                reader->overscroll = 0;
            reader->overscroll += distance / desk_window_scale(&reader->window);
            if (fabs(reader->overscroll) < FLIP_DISTANCE)
                return;
        }
        go_to(reader, reader->index + (forward ? 1 : -1), forward ? PLACE_TOP : PLACE_BOTTOM);
        return;
    }
    reader->overscroll = 0;
    reader->position = fmin(fmax(reader->position + distance / geometry.scroll_max, 0), 1);
    desk_window_redraw(&reader->window);
}

/* Space: a window's height less a little overlap, then the next page. */
static void scroll_screen(struct reader *reader, int direction)
{
    int width, height;
    desk_window_buffer_size(&reader->window, &width, &height);
    scroll_by(reader, direction * height * (1 - SCREEN_OVERLAP), true);
}

static void scroll_step(struct reader *reader, int direction)
{
    scroll_by(reader, direction * SCROLL_STEP * desk_window_scale(&reader->window), true);
}

/* Handle a key press. Return whether holding it should repeat. */
static bool key_action(struct reader *reader, xkb_keysym_t sym)
{
    bool shift = desk_keyboard_mods(&reader->keyboard) & DESK_MOD_SHIFT;
    switch (sym) {
    case XKB_KEY_q:
    case XKB_KEY_Escape:
        reader->running = false;
        return false;
    case XKB_KEY_Next:
    case XKB_KEY_KP_Next:
    case XKB_KEY_Right:
        go_to(reader, reader->index + 1, PLACE_TOP);
        return true;
    case XKB_KEY_Prior:
    case XKB_KEY_KP_Prior:
    case XKB_KEY_Left:
        go_to(reader, reader->index - 1, PLACE_TOP);
        return true;
    case XKB_KEY_space:
        scroll_screen(reader, shift ? -1 : 1);
        return true;
    case XKB_KEY_Down:
    case XKB_KEY_j:
        scroll_step(reader, 1);
        return true;
    case XKB_KEY_Up:
    case XKB_KEY_k:
        scroll_step(reader, -1);
        return true;
    case XKB_KEY_Home:
    case XKB_KEY_KP_Home:
        go_to(reader, 0, PLACE_TOP);
        return false;
    case XKB_KEY_End:
    case XKB_KEY_KP_End:
        go_to(reader, reader->page_count - 1, PLACE_TOP);
        return false;
    default:
        return false;
    }
}

/* Window */

/* When the compositor leaves the size to page (floating): most of the
   output's height, as wide as the first page is at that height. */
static void initial_size(void *data, DeskWindow *window, int *width, int *height)
{
    const struct reader *reader = data;
    int bound_width = window->bounds_width, bound_height = window->bounds_height;
    *height = (int)lround((bound_height > 0 ? bound_height : FALLBACK_HEIGHT) * INITIAL_SHARE);
    double aspect = 1 / 1.4142; /* A4 portrait, when the page didn't load. */
    if (reader->page)
        aspect = (reader->bounds.x1 - reader->bounds.x0) / (reader->bounds.y1 - reader->bounds.y0);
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

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface,
                          wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    (void)surface;
    (void)x;
    (void)y;
    struct reader *reader = data;
    reader->pointer_serial = serial;
    if (reader->cursor_shape)
        wp_cursor_shape_device_v1_set_shape(reader->cursor_shape, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface)
{
    (void)data;
    (void)pointer;
    (void)serial;
    (void)surface;
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    (void)pointer;
    (void)time;
    (void)x;
    (void)y;
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time,
                           uint32_t button, uint32_t state)
{
    (void)pointer;
    (void)serial;
    (void)time;
    struct reader *reader = data;
    if (state != WL_POINTER_BUTTON_STATE_PRESSED)
        return;
    /* The side buttons turn pages until 0.3 makes them back and forward. */
    if (button == BTN_EXTRA || button == BTN_FORWARD)
        go_to(reader, reader->index + 1, PLACE_TOP);
    else if (button == BTN_SIDE || button == BTN_BACK)
        go_to(reader, reader->index - 1, PLACE_TOP);
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis, wl_fixed_t value)
{
    (void)pointer;
    (void)time;
    struct reader *reader = data;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
        reader->axis_value += wl_fixed_to_double(value);
}

static void pointer_axis_value120(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t value120)
{
    (void)pointer;
    struct reader *reader = data;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        reader->axis_value120 += value120;
        reader->axis_wheel = true;
    }
}

/* A wheel scrolls WHEEL_STEP per notch, a touchpad by its distance. */
static void pointer_frame(void *data, struct wl_pointer *pointer)
{
    (void)pointer;
    struct reader *reader = data;
    double scale = desk_window_scale(&reader->window);
    if (reader->axis_wheel)
        scroll_by(reader, reader->axis_value120 / 120.0 * WHEEL_STEP * scale, true);
    else if (reader->axis_value != 0)
        scroll_by(reader, reader->axis_value * scale, false);
    reader->axis_value = 0;
    reader->axis_value120 = 0;
    reader->axis_wheel = false;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source)
{
    (void)data;
    (void)pointer;
    (void)source;
}

/* A touchpad gesture ended: the next one starts counting afresh. */
static void pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis)
{
    (void)pointer;
    (void)time;
    struct reader *reader = data;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
        reader->overscroll = 0;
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

/* Dispatch Wayland events and key repeats until the window closes. */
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
        struct pollfd fds[2] = {
            { .fd = wl_display_get_fd(display), .events = POLLIN },
            { .fd = reader->repeat.fd, .events = POLLIN },
        };
        if (poll(fds, 2, -1) < 0) {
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
          "  Page Down, Right   Next page\n"
          "  Page Up, Left      Previous page\n"
          "  Space, Shift+Space Down or up a screen, on to the next or previous page\n"
          "  Down, Up, j, k     Scroll (also the wheel and touchpad)\n"
          "  Home, End          First, last page\n"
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
        .path = argv[optind], .repeat = { .fd = -1 }, .running = true, .pixmap_index = -1,
    };
    reader.context = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    if (!reader.context) {
        fprintf(stderr, "page: out of memory\n");
        return EXIT_FAILED;
    }
    fz_set_error_callback(reader.context, quiet_error, NULL);
    fz_set_warning_callback(reader.context, print_warning, NULL);
    int status = EXIT_CLOSED;
    char error[256];
    if (!open_document(&reader, error, sizeof error)) {
        fprintf(stderr, "page: %s: %s\n", strcmp(reader.path, "-") == 0 ? "stdin" : reader.path, error);
        status = EXIT_FAILED;
        goto done;
    }
    load_page(&reader, page > reader.page_count ? reader.page_count - 1 : (int)page - 1);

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
done:
    desk_repeat_close(&reader.repeat);
    drop_pixmap(&reader);
    fz_drop_page(reader.context, reader.page);
    fz_drop_document(reader.context, reader.document);
    fz_drop_context(reader.context);
    free(reader.stdin_data);
    return status;
}
