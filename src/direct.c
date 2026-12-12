/* A video handed straight to the compositor: while nothing but a video shows
   on a surface (the wallpaper, its changes over), the frames the graphics
   card decoded go to the compositor as they are (NV12 DMA-BUFs), on a
   subsurface over it, cut and scaled by its viewport. Nothing is drawn here
   then: the compositor, which composites anyway, converts the colours as it
   does, instead of three full-screen passes here before it.

   Where that can't be (the processor decodes, or the compositor lacks a
   protocol or the format), direct_frame says no and render.c draws it. */
#define _GNU_SOURCE
#include "callia.h"

#include "color-representation-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "viewporter-client-protocol.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define FOURCC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define FORMAT_R8 FOURCC('R', '8', ' ', ' ')
#define FORMAT_NV12 FOURCC('N', 'V', '1', '2')

#define SLOTS 32 /* The decoder's surfaces, at most. */

/* What the compositor has. */
static struct {
    struct wl_compositor *compositor;
    struct wl_subcompositor *subcompositor;
    struct wp_viewporter *viewporter;
    struct zwp_linux_dmabuf_v1 *dmabuf;
    struct wp_color_representation_manager_v1 *colours;
    uint64_t *modifiers; /* NV12's. */
    size_t modifier_count;
    uint32_t known; /* Coefficients and ranges it takes: bits, by colour_bit. */
    int held;       /* Frames the compositor has, on all surfaces. */
} c;

/* One of the decoder's surfaces as the compositor's buffer: they come round
   again, so each is imported once. */
struct slot {
    struct wl_buffer *buffer;
    dev_t device;
    ino_t inode;
    int offset;
    void *frame; /* Held while the compositor reads it. */
    struct direct *owner;
};

enum trial { TRIAL_NONE, TRIAL_ASKED, TRIAL_TAKEN, TRIAL_REFUSED };

struct direct {
    struct wl_surface *surface;
    struct wl_subsurface *subsurface;
    struct wp_viewport *viewport;
    struct wp_color_representation_surface_v1 *colours;
    struct wl_callback *callback; /* Until the compositor wants another frame. */
    struct zwp_linux_buffer_params_v1 *asked;
    enum trial trial; /* Whether it takes this video's frames. */
    char *path;       /* The video. */
    enum fit fit;
    int width, height; /* The surface's, logical. */
    int frame_width, frame_height, colour;
    uint32_t luma; /* The first plane's format. */
    uint64_t modifier;
    uint64_t serial; /* The last frame shown. */
    bool missed;     /* A frame came before the compositor wanted it. */
    bool mapped;
    struct slot slots[SLOTS];
};

/* The compositor */

static void dmabuf_format(void *data, struct zwp_linux_dmabuf_v1 *dmabuf, uint32_t format)
{
    (void)data, (void)dmabuf, (void)format;
}

static void dmabuf_modifier(void *data, struct zwp_linux_dmabuf_v1 *dmabuf, uint32_t format, uint32_t high,
                            uint32_t low)
{
    (void)data, (void)dmabuf;
    if (format != FORMAT_NV12)
        return;
    uint64_t *grown = realloc(c.modifiers, (c.modifier_count + 1) * sizeof *grown);
    if (!grown)
        return;
    c.modifiers = grown;
    c.modifiers[c.modifier_count++] = (uint64_t)high << 32 | low;
}

static const struct zwp_linux_dmabuf_v1_listener dmabuf_listener = {.format = dmabuf_format,
                                                                    .modifier = dmabuf_modifier};

static uint32_t coefficients_of(int colours)
{
    return colours == 709    ? WP_COLOR_REPRESENTATION_SURFACE_V1_COEFFICIENTS_BT709
           : colours == 2020 ? WP_COLOR_REPRESENTATION_SURFACE_V1_COEFFICIENTS_BT2020
                             : WP_COLOR_REPRESENTATION_SURFACE_V1_COEFFICIENTS_BT601;
}

static uint32_t range_of(bool full)
{
    return full ? WP_COLOR_REPRESENTATION_SURFACE_V1_RANGE_FULL : WP_COLOR_REPRESENTATION_SURFACE_V1_RANGE_LIMITED;
}

static int colour_bit(uint32_t coefficients, uint32_t range)
{
    return (int)(coefficients * 2 + (range == WP_COLOR_REPRESENTATION_SURFACE_V1_RANGE_FULL));
}

static void colours_alpha(void *data, struct wp_color_representation_manager_v1 *manager, uint32_t mode)
{
    (void)data, (void)manager, (void)mode;
}

static void colours_known(void *data, struct wp_color_representation_manager_v1 *manager, uint32_t coefficients,
                          uint32_t range)
{
    (void)data, (void)manager;
    if (coefficients < 15)
        c.known |= 1u << colour_bit(coefficients, range);
}

static void colours_done(void *data, struct wp_color_representation_manager_v1 *manager)
{
    (void)data, (void)manager;
}

static const struct wp_color_representation_manager_v1_listener colours_listener = {
    .supported_alpha_mode = colours_alpha, .supported_coefficients_and_ranges = colours_known, .done = colours_done};

/* A global the compositor has: bound, if it's one of these. Others bind some
   of them too. */
void direct_global(struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    if (strcmp(interface, wl_compositor_interface.name) == 0 && version >= 4 && !c.compositor) {
        c.compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
    } else if (strcmp(interface, wl_subcompositor_interface.name) == 0 && !c.subcompositor) {
        c.subcompositor = wl_registry_bind(registry, name, &wl_subcompositor_interface, 1);
    } else if (strcmp(interface, wp_viewporter_interface.name) == 0 && !c.viewporter) {
        c.viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    } else if (strcmp(interface, zwp_linux_dmabuf_v1_interface.name) == 0 && version >= 3 && !c.dmabuf) {
        /* 3: the modifiers come as events. */
        c.dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, 3);
        zwp_linux_dmabuf_v1_add_listener(c.dmabuf, &dmabuf_listener, NULL);
    } else if (strcmp(interface, wp_color_representation_manager_v1_interface.name) == 0 && !c.colours) {
        c.colours = wl_registry_bind(registry, name, &wp_color_representation_manager_v1_interface, 1);
        wp_color_representation_manager_v1_add_listener(c.colours, &colours_listener, NULL);
    }
}

void direct_stop(void)
{
    if (c.colours)
        wp_color_representation_manager_v1_destroy(c.colours);
    if (c.dmabuf)
        zwp_linux_dmabuf_v1_destroy(c.dmabuf);
    if (c.viewporter)
        wp_viewporter_destroy(c.viewporter);
    if (c.subcompositor)
        wl_subcompositor_destroy(c.subcompositor);
    if (c.compositor)
        wl_compositor_destroy(c.compositor);
    free(c.modifiers);
    memset(&c, 0, sizeof c);
}

/* Buffers */

static void slot_release(struct slot *slot)
{
    if (!slot->frame)
        return;
    video_let_go(slot->frame);
    slot->frame = NULL;
    --c.held;
}

static void buffer_released(void *data, struct wl_buffer *buffer)
{
    struct slot *slot = data;
    slot_release(slot);
    if (!slot->owner->mapped) { /* Not shown any more: its memory goes. */
        wl_buffer_destroy(buffer);
        *slot = (struct slot){0};
    }
}

static const struct wl_buffer_listener buffer_listener = {.release = buffer_released};

static struct zwp_linux_buffer_params_v1 *params_for(const struct video_frame *frame)
{
    struct zwp_linux_buffer_params_v1 *params = zwp_linux_dmabuf_v1_create_params(c.dmabuf);
    for (uint32_t i = 0; i < 2; ++i)
        zwp_linux_buffer_params_v1_add(params, frame->planes[i].fd, i, (uint32_t)frame->planes[i].offset,
                                       (uint32_t)frame->planes[i].pitch, (uint32_t)(frame->planes[i].modifier >> 32),
                                       (uint32_t)(frame->planes[i].modifier & 0xffffffff));
    return params;
}

static void trial_end(struct direct *d, enum trial trial)
{
    if (d->asked)
        zwp_linux_buffer_params_v1_destroy(d->asked);
    d->asked = NULL;
    d->trial = trial;
}

static void trial_created(void *data, struct zwp_linux_buffer_params_v1 *params, struct wl_buffer *buffer)
{
    (void)params;
    wl_buffer_destroy(buffer);
    trial_end(data, TRIAL_TAKEN);
}

static void trial_failed(void *data, struct zwp_linux_buffer_params_v1 *params)
{
    (void)params;
    trial_end(data, TRIAL_REFUSED);
}

static const struct zwp_linux_buffer_params_v1_listener trial_listener = {.created = trial_created,
                                                                          .failed = trial_failed};

/* Whether frames like this may go: the first is imported on trial, as a
   refusal without one could end the connection. */
static bool frame_taken(struct direct *d, const struct video_frame *frame)
{
    int colour = colour_bit(coefficients_of(frame->colours), range_of(frame->full_range));
    if (d->trial != TRIAL_NONE && frame->width == d->frame_width && frame->height == d->frame_height &&
        frame->planes[0].fourcc == d->luma && frame->planes[0].modifier == d->modifier && colour == d->colour)
        return d->trial == TRIAL_TAKEN;
    trial_end(d, TRIAL_REFUSED);
    d->frame_width = frame->width, d->frame_height = frame->height;
    d->luma = frame->planes[0].fourcc, d->modifier = frame->planes[0].modifier, d->colour = colour;
    /* Not 10 bits: KWin 6.8 shows P010 too bright. */
    if (d->luma != FORMAT_R8 || frame->planes[1].modifier != d->modifier || frame->width % 2 || frame->height % 2)
        return false;
    /* Untold, compositors take video to be 709's, limited. */
    if (!(c.known & 1u << colour) && !(frame->colours == 709 && !frame->full_range))
        return false;
    bool listed = false;
    for (size_t i = 0; i < c.modifier_count && !listed; ++i)
        listed = c.modifiers[i] == d->modifier;
    if (!listed)
        return false;
    d->trial = TRIAL_ASKED;
    d->asked = params_for(frame);
    zwp_linux_buffer_params_v1_add_listener(d->asked, &trial_listener, d);
    zwp_linux_buffer_params_v1_create(d->asked, frame->width, frame->height, FORMAT_NV12, 0);
    return false;
}

static struct slot *slot_for(struct direct *d, const struct video_frame *frame)
{
    struct stat file;
    if (fstat(frame->planes[0].fd, &file) != 0)
        return NULL;
    struct slot *empty = NULL;
    for (int i = 0; i < SLOTS; ++i) {
        struct slot *slot = &d->slots[i];
        if (!slot->buffer)
            empty = empty ? empty : slot;
        else if (slot->inode == file.st_ino && slot->device == file.st_dev && slot->offset == frame->planes[0].offset)
            return slot;
    }
    if (!empty)
        return NULL;
    struct zwp_linux_buffer_params_v1 *params = params_for(frame);
    struct wl_buffer *buffer =
        zwp_linux_buffer_params_v1_create_immed(params, frame->width, frame->height, FORMAT_NV12, 0);
    zwp_linux_buffer_params_v1_destroy(params);
    if (!buffer)
        return NULL;
    *empty = (struct slot){.buffer = buffer, .device = file.st_dev, .inode = file.st_ino,
                           .offset = frame->planes[0].offset, .owner = d};
    wl_buffer_add_listener(buffer, &buffer_listener, empty);
    return empty;
}

/* Showing */

static void show(struct direct *d);

static void frame_done(void *data, struct wl_callback *callback, uint32_t time)
{
    (void)time;
    struct direct *d = data;
    wl_callback_destroy(callback);
    d->callback = NULL;
    if (d->missed && d->mapped)
        show(d);
}

static const struct wl_callback_listener frame_listener = {.done = frame_done};

/* The video's newest frame onto the subsurface, if it's one not shown yet
   and the compositor is ready for it. */
static void show(struct direct *d)
{
    struct video *video = render_video(d->path);
    if (!video)
        return;
    if (d->callback || c.held >= VIDEO_HELD) {
        d->missed = true;
        return;
    }
    d->missed = false;
    struct video_frame frame;
    uint64_t serial;
    void *held = video_hold(video, &frame, &serial);
    if (!held) {
        if (!serial) /* The processor decodes it after all. */
            trial_end(d, TRIAL_REFUSED);
        return;
    }
    struct slot *slot = NULL;
    if ((d->mapped && serial == d->serial) || !frame_taken(d, &frame) || !(slot = slot_for(d, &frame)) ||
        slot->frame) {
        video_let_go(held);
        return;
    }
    slot->frame = held;
    ++c.held;
    d->serial = serial;

    /* The part of it that shows, in its pixels. */
    double x = 0, y = 0, w = frame.width, h = frame.height;
    if (d->fit != FIT_FILL) {
        double s = fmax(d->width / w, d->height / h);
        w = fmin(w, d->width / s), h = fmin(h, d->height / s);
        x = (frame.width - w) / 2, y = (frame.height - h) / 2;
    }
    /* Rounded towards its inside: past the edge is a protocol error. */
    wp_viewport_set_source(d->viewport, (wl_fixed_t)ceil(x * 256), (wl_fixed_t)ceil(y * 256),
                           (wl_fixed_t)floor(w * 256) - 1, (wl_fixed_t)floor(h * 256) - 1);
    wp_viewport_set_destination(d->viewport, d->width, d->height);
    if (d->colours)
        wp_color_representation_surface_v1_set_coefficients_and_range(d->colours, coefficients_of(frame.colours),
                                                                      range_of(frame.full_range));
    struct wl_region *opaque = wl_compositor_create_region(c.compositor);
    wl_region_add(opaque, 0, 0, d->width, d->height);
    wl_surface_set_opaque_region(d->surface, opaque);
    wl_region_destroy(opaque);
    wl_surface_attach(d->surface, slot->buffer, 0, 0);
    wl_surface_damage_buffer(d->surface, 0, 0, frame.width, frame.height);
    d->callback = wl_surface_frame(d->surface);
    wl_callback_add_listener(d->callback, &frame_listener, d);
    wl_surface_commit(d->surface);
    if (!d->mapped)
        wl_subsurface_set_desync(d->subsurface);
    d->mapped = true;
}

/* A surface on which only this video shows, about to be committed: from its
   next frame on, direct_frame may show it. */
struct direct *direct_open(struct direct *d, struct wl_surface *parent, const char *path, enum fit fit, int width,
                           int height)
{
    if (!c.compositor || !c.subcompositor || !c.viewporter || !c.modifier_count)
        return NULL;
    if (!d) {
        d = calloc(1, sizeof *d);
        if (!d)
            return NULL;
        d->surface = wl_compositor_create_surface(c.compositor);
        d->subsurface = wl_subcompositor_get_subsurface(c.subcompositor, d->surface, parent);
        d->viewport = wp_viewporter_get_viewport(c.viewporter, d->surface);
        if (c.colours)
            d->colours = wp_color_representation_manager_v1_get_surface(c.colours, d->surface);
        /* Clicks are the surface's under it. */
        struct wl_region *none = wl_compositor_create_region(c.compositor);
        wl_surface_set_input_region(d->surface, none);
        wl_region_destroy(none);
    }
    if (!d->path || strcmp(d->path, path) != 0) {
        direct_hide(d);
        free(d->path);
        d->path = strdup(path);
        trial_end(d, TRIAL_NONE);
        d->serial = 0;
    }
    if (d->trial != TRIAL_TAKEN)
        direct_hide(d);
    if (d->width != width || d->height != height || d->fit != fit)
        d->serial = 0; /* Placed again, the frame on it too. */
    d->width = width, d->height = height, d->fit = fit;
    return d;
}

/* A frame came. False: not shown here, so it's to be drawn. */
bool direct_frame(struct direct *d)
{
    if (!d || !d->path)
        return false;
    show(d);
    return d->mapped && d->trial == TRIAL_TAKEN;
}

/* Gone with the parent's next commit, which shows what's to be seen instead:
   until then the frame stays. */
void direct_hide(struct direct *d)
{
    if (!d || !d->mapped)
        return;
    wl_subsurface_set_sync(d->subsurface);
    wl_surface_attach(d->surface, NULL, 0, 0);
    wl_surface_commit(d->surface);
    d->mapped = false;
    /* Those the compositor still has go as it lets go of them. */
    for (int i = 0; i < SLOTS; ++i) {
        if (d->slots[i].buffer && !d->slots[i].frame) {
            wl_buffer_destroy(d->slots[i].buffer);
            d->slots[i] = (struct slot){0};
        }
    }
}

void direct_close(struct direct *d)
{
    if (!d)
        return;
    trial_end(d, TRIAL_NONE);
    if (d->callback)
        wl_callback_destroy(d->callback);
    if (d->colours)
        wp_color_representation_surface_v1_destroy(d->colours);
    wp_viewport_destroy(d->viewport);
    wl_subsurface_destroy(d->subsurface);
    wl_surface_destroy(d->surface);
    for (int i = 0; i < SLOTS; ++i) {
        if (d->slots[i].buffer)
            wl_buffer_destroy(d->slots[i].buffer);
        slot_release(&d->slots[i]);
    }
    free(d->path);
    free(d);
}
