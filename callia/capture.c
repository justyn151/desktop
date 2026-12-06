/* Window thumbnails, for the switcher: a window captured through
   ext-image-copy-capture-v1 from its ext-foreign-toplevel-image-capture-
   source, into shared memory, shrunk to a thumbnail and handed to the
   compositor service, which puts it among the images Image draws.

   livia offers the source (0.10); the window is named by its identifier in
   ext-foreign-toplevel-list-v1, which livia-mode-v1 version 3 ties to the
   window list's handles. A capture is a session kept while the switcher
   shows the window, each capture_window() one more frame of it. */
#define _GNU_SOURCE
#include "callia.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>

#include "desk.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"

#define THUMB_WIDTH 480 /* At most, in pixels: room for the switcher's cards at scale 1.5. */
#define THUMB_HEIGHT 300

/* The shm formats a frame can come in, best first, and where each byte of
   a pixel is (wl_shm's formats are little-endian: ARGB8888 is B G R A in
   memory). A GPU renderer may offer only one, such as BGR888. */
static const struct pixel_format {
    uint32_t format;
    int bytes, r, g, b, a; /* a: -1, opaque. */
} formats[] = {
    {WL_SHM_FORMAT_ARGB8888, 4, 2, 1, 0, 3}, {WL_SHM_FORMAT_XRGB8888, 4, 2, 1, 0, -1},
    {WL_SHM_FORMAT_ABGR8888, 4, 0, 1, 2, 3}, {WL_SHM_FORMAT_XBGR8888, 4, 0, 1, 2, -1},
    {WL_SHM_FORMAT_BGR888, 3, 0, 1, 2, -1},  {WL_SHM_FORMAT_RGB888, 3, 2, 1, 0, -1},
};

/* A window in ext-foreign-toplevel-list: only its identifier matters here. */
struct handle {
    struct wl_list link;
    struct ext_foreign_toplevel_handle_v1 *handle;
    char *identifier;
};

struct capture {
    struct wl_list link;
    long long id; /* The compositor service's window. */
    struct ext_image_capture_source_v1 *source;
    struct ext_image_copy_capture_session_v1 *session;
    struct ext_image_copy_capture_frame_v1 *frame;
    /* What the session takes, from its last done. */
    int width, height;
    const struct pixel_format *format; /* NULL: none offered that callia reads. */
    bool constrained;
    /* The buffer frames are copied into. */
    struct wl_buffer *buffer;
    void *data;
    size_t size;
    int buffer_width, buffer_height;
    const struct pixel_format *buffer_format;
    bool wanted; /* A frame asked for and not yet started. */
};

static struct {
    struct ext_foreign_toplevel_list_v1 *list;
    struct ext_foreign_toplevel_image_capture_source_manager_v1 *sources;
    struct ext_image_copy_capture_manager_v1 *copy;
    struct wl_list handles, captures;
} c = {.handles = {&c.handles, &c.handles}, .captures = {&c.captures, &c.captures}};

/* The toplevel list */

static void handle_closed(void *data, struct ext_foreign_toplevel_handle_v1 *handle)
{
    (void)handle;
    struct handle *h = data;
    ext_foreign_toplevel_handle_v1_destroy(h->handle);
    wl_list_remove(&h->link);
    free(h->identifier);
    free(h);
}

static void handle_done(void *data, struct ext_foreign_toplevel_handle_v1 *handle)
{
    (void)data, (void)handle;
}

static void handle_title(void *data, struct ext_foreign_toplevel_handle_v1 *handle, const char *title)
{
    (void)data, (void)handle, (void)title;
}

static void handle_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *handle, const char *app_id)
{
    (void)data, (void)handle, (void)app_id;
}

static void handle_identifier(void *data, struct ext_foreign_toplevel_handle_v1 *handle, const char *identifier)
{
    (void)handle;
    struct handle *h = data;
    free(h->identifier);
    h->identifier = strdup(identifier);
}

static const struct ext_foreign_toplevel_handle_v1_listener handle_listener = {
    .closed = handle_closed, .done = handle_done, .title = handle_title, .app_id = handle_app_id,
    .identifier = handle_identifier};

static void list_toplevel(void *data, struct ext_foreign_toplevel_list_v1 *list,
                          struct ext_foreign_toplevel_handle_v1 *handle)
{
    (void)data, (void)list;
    struct handle *h = calloc(1, sizeof *h);
    if (!h) {
        ext_foreign_toplevel_handle_v1_destroy(handle);
        return;
}
    h->handle = handle;
    wl_list_insert(&c.handles, &h->link);
    ext_foreign_toplevel_handle_v1_add_listener(handle, &handle_listener, h);
}

static void list_finished(void *data, struct ext_foreign_toplevel_list_v1 *list)
{
    (void)data;
    ext_foreign_toplevel_list_v1_destroy(list);
    c.list = NULL;
}

static const struct ext_foreign_toplevel_list_v1_listener list_listener = {.toplevel = list_toplevel,
                                                                          .finished = list_finished};

bool capture_bind(struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    (void)version;
    if (strcmp(interface, ext_foreign_toplevel_list_v1_interface.name) == 0 && !c.list) {
        c.list = wl_registry_bind(registry, name, &ext_foreign_toplevel_list_v1_interface, 1);
        ext_foreign_toplevel_list_v1_add_listener(c.list, &list_listener, NULL);
        return true;
}
    if (strcmp(interface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name) == 0 && !c.sources) {
        c.sources = wl_registry_bind(registry, name, &ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
        return true;
    }
    if (strcmp(interface, ext_image_copy_capture_manager_v1_interface.name) == 0 && !c.copy) {
        c.copy = wl_registry_bind(registry, name, &ext_image_copy_capture_manager_v1_interface, 1);
        return true;
    }
    return false;
}

bool capture_available(void)
{
    return c.list && c.sources && c.copy;
}

/* Captures */

static void buffer_free(struct capture *capture)
{
    if (capture->buffer)
        wl_buffer_destroy(capture->buffer);
    if (capture->data)
        munmap(capture->data, capture->size);
    capture->buffer = NULL;
    capture->data = NULL;
    capture->size = 0;
}

static void capture_free(struct capture *capture)
{
    if (capture->frame)
        ext_image_copy_capture_frame_v1_destroy(capture->frame);
    if (capture->session)
        ext_image_copy_capture_session_v1_destroy(capture->session);
    if (capture->source)
        ext_image_capture_source_v1_destroy(capture->source);
    buffer_free(capture);
    wl_list_remove(&capture->link);
    free(capture);
}

/* A buffer of the size and format the session asked for last. */
static bool buffer_ready(struct capture *capture)
{
    if (capture->buffer && capture->buffer_width == capture->width && capture->buffer_height == capture->height &&
        capture->buffer_format == capture->format)
        return true;
    buffer_free(capture);
    struct wl_shm *shm = callia_shm();
    if (!shm || capture->width <= 0 || capture->height <= 0)
        return false;
    int stride = capture->width * capture->format->bytes;
    size_t size = (size_t)stride * (size_t)capture->height;
    int fd = desk_shm_open(size);
    if (fd < 0)
        return false;
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        close(fd);
        return false;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    capture->buffer = wl_shm_pool_create_buffer(pool, 0, capture->width, capture->height, stride,
                                                capture->format->format);
    wl_shm_pool_destroy(pool);
    close(fd);
    capture->data = data;
    capture->size = size;
    capture->buffer_width = capture->width, capture->buffer_height = capture->height;
    capture->buffer_format = capture->format;
    return capture->buffer != NULL;
}

static const struct ext_image_copy_capture_frame_v1_listener frame_listener;

/* A frame, when one is wanted and the session has said what it takes. */
static void frame_start(struct capture *capture)
{
    if (!capture->wanted || capture->frame || !capture->constrained || !buffer_ready(capture))
        return;
    capture->wanted = false;
    capture->frame = ext_image_copy_capture_session_v1_create_frame(capture->session);
    ext_image_copy_capture_frame_v1_add_listener(capture->frame, &frame_listener, capture);
    ext_image_copy_capture_frame_v1_attach_buffer(capture->frame, capture->buffer);
    ext_image_copy_capture_frame_v1_damage_buffer(capture->frame, 0, 0, capture->width, capture->height);
    ext_image_copy_capture_frame_v1_capture(capture->frame);
}

/* The frame (premultiplied, in one of formats), averaged down into a
   thumbnail of premultiplied RGBA. */
static void thumbnail(struct capture *capture)
{
    int w = capture->width, h = capture->height;
    double shrink = 1;
    if (w > THUMB_WIDTH)
        shrink = (double)w / THUMB_WIDTH;
    if (h / shrink > THUMB_HEIGHT)
        shrink = (double)h / THUMB_HEIGHT;
    int tw = (int)(w / shrink + 0.5), th = (int)(h / shrink + 0.5);
    tw = tw < 1 ? 1 : tw, th = th < 1 ? 1 : th;
    unsigned char *out = malloc((size_t)tw * (size_t)th * 4);
    if (!out)
        return;
    const unsigned char *in = capture->data;
    const struct pixel_format *f = capture->format;
    size_t stride = (size_t)w * (size_t)f->bytes;
    for (int ty = 0; ty < th; ++ty) {
        int y0 = ty * h / th, y1 = (ty + 1) * h / th;
        y1 = y1 > y0 ? y1 : y0 + 1;
        for (int tx = 0; tx < tw; ++tx) {
            int x0 = tx * w / tw, x1 = (tx + 1) * w / tw;
            x1 = x1 > x0 ? x1 : x0 + 1;
            /* At most 4 by 4 samples: enough for a thumbnail, quick on a 4K window. */
            int sy = (y1 - y0 + 3) / 4, sx = (x1 - x0 + 3) / 4;
            unsigned sum[4] = {0}, n = 0;
            for (int y = y0; y < y1; y += sy) {
                const unsigned char *row = in + (size_t)y * stride;
                for (int x = x0; x < x1; x += sx) {
                    const unsigned char *p = row + (size_t)x * (size_t)f->bytes;
                    sum[0] += p[f->r], sum[1] += p[f->g], sum[2] += p[f->b], sum[3] += f->a < 0 ? 255 : p[f->a];
                    ++n;
                }
            }
            unsigned char *o = out + ((size_t)ty * (size_t)tw + (size_t)tx) * 4;
            for (int i = 0; i < 4; ++i)
                o[i] = (unsigned char)(sum[i] / n);
        }
    }
    compositor_thumbnail(capture->id, out, tw, th);
    free(out);
}

static void frame_transform(void *data, struct ext_image_copy_capture_frame_v1 *frame, uint32_t transform)
{
    (void)data, (void)frame, (void)transform;
}

static void frame_damage(void *data, struct ext_image_copy_capture_frame_v1 *frame, int32_t x, int32_t y, int32_t w,
                         int32_t h)
{
    (void)data, (void)frame, (void)x, (void)y, (void)w, (void)h;
}

static void frame_presentation_time(void *data, struct ext_image_copy_capture_frame_v1 *frame, uint32_t hi,
                                    uint32_t lo, uint32_t nsec)
{
    (void)data, (void)frame, (void)hi, (void)lo, (void)nsec;
}

static void frame_ready(void *data, struct ext_image_copy_capture_frame_v1 *frame)
{
    (void)frame;
    struct capture *capture = data;
    ext_image_copy_capture_frame_v1_destroy(capture->frame);
    capture->frame = NULL;
    thumbnail(capture);
    frame_start(capture); /* Asked for again meanwhile. */
}

static void frame_failed(void *data, struct ext_image_copy_capture_frame_v1 *frame, uint32_t reason)
{
    (void)frame;
    struct capture *capture = data;
    ext_image_copy_capture_frame_v1_destroy(capture->frame);
    capture->frame = NULL;
    if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS)
        capture->wanted = true; /* Again once the session says what it takes now. */
}

static const struct ext_image_copy_capture_frame_v1_listener frame_listener = {
    .transform = frame_transform, .damage = frame_damage, .presentation_time = frame_presentation_time,
    .ready = frame_ready, .failed = frame_failed};

static void session_buffer_size(void *data, struct ext_image_copy_capture_session_v1 *session, uint32_t width,
                                uint32_t height)
{
    (void)session;
    struct capture *capture = data;
    capture->width = (int)width, capture->height = (int)height;
    capture->format = NULL; /* Offered again before done. */
}

static void session_shm_format(void *data, struct ext_image_copy_capture_session_v1 *session, uint32_t format)
{
    (void)session;
    struct capture *capture = data;
    for (size_t i = 0; i < sizeof formats / sizeof *formats; ++i) {
        if (formats[i].format == format && (!capture->format || &formats[i] < capture->format))
            capture->format = &formats[i];
    }
}

static void session_dmabuf_device(void *data, struct ext_image_copy_capture_session_v1 *session,
                                  struct wl_array *device)
{
    (void)data, (void)session, (void)device;
}

static void session_dmabuf_format(void *data, struct ext_image_copy_capture_session_v1 *session, uint32_t format,
                                  struct wl_array *modifiers)
{
    (void)data, (void)session, (void)format, (void)modifiers;
}

static void session_done(void *data, struct ext_image_copy_capture_session_v1 *session)
{
    (void)session;
    struct capture *capture = data;
    capture->constrained = capture->format && capture->width > 0 && capture->height > 0;
    frame_start(capture);
}

static void session_stopped(void *data, struct ext_image_copy_capture_session_v1 *session)
{
    (void)session;
    capture_free(data); /* The window went: no more of it. */
}

static const struct ext_image_copy_capture_session_v1_listener session_listener = {
    .buffer_size = session_buffer_size, .shm_format = session_shm_format, .dmabuf_device = session_dmabuf_device,
    .dmabuf_format = session_dmabuf_format, .done = session_done, .stopped = session_stopped};

/* A frame of window ID, ext-foreign-toplevel-list's IDENTIFIER: the first
   opens a session, the others reuse it. The thumbnail goes to
   compositor_thumbnail when it's ready. */
void capture_window(long long id, const char *identifier)
{
    if (!capture_available() || !identifier)
        return;
    struct capture *capture;
    wl_list_for_each(capture, &c.captures, link) {
        if (capture->id == id) {
            capture->wanted = true;
            frame_start(capture);
            return;
        }
    }
    struct handle *h, *found = NULL;
    wl_list_for_each(h, &c.handles, link) {
        if (h->identifier && strcmp(h->identifier, identifier) == 0)
            found = h;
    }
    if (!found || !(capture = calloc(1, sizeof *capture)))
        return;
    capture->id = id;
    capture->wanted = true;
    wl_list_insert(&c.captures, &capture->link);
    capture->source = ext_foreign_toplevel_image_capture_source_manager_v1_create_source(c.sources, found->handle);
    capture->session = ext_image_copy_capture_manager_v1_create_session(c.copy, capture->source, 0);
    ext_image_copy_capture_session_v1_add_listener(capture->session, &session_listener, capture);
}

/* Every session closed and its memory freed: the switcher has closed. */
void capture_stop_all(void)
{
    struct capture *capture, *next;
    wl_list_for_each_safe(capture, next, &c.captures, link) capture_free(capture);
}

void capture_finish(void)
{
    capture_stop_all();
    struct handle *h, *next;
    wl_list_for_each_safe(h, next, &c.handles, link) {
        ext_foreign_toplevel_handle_v1_destroy(h->handle);
        wl_list_remove(&h->link);
        free(h->identifier);
        free(h);
    }
    if (c.list)
        ext_foreign_toplevel_list_v1_destroy(c.list);
    if (c.sources)
        ext_foreign_toplevel_image_capture_source_manager_v1_destroy(c.sources);
    if (c.copy)
        ext_image_copy_capture_manager_v1_destroy(c.copy);
    c.list = NULL, c.sources = NULL, c.copy = NULL;
}
