/* Videos as images: an Image whose path is a video (MP4, WebM, MKV, MOV, an
   animated GIF) plays it, muted and looping, so the wallpaper and anything
   else drawing an Image can move. FFmpeg's libraries decode on a thread of
   the video's own, paced by the frames' timestamps (a 24 fps clip doesn't
   run fast on a 144 Hz screen), and each frame that's due wakes the loop
   (video_fd), which draws what shows it: nothing is drawn between frames.
   At the end it seeks back to the start and carries on. Nobody drawing it
   for half a second (hidden by a window, gone) pauses it.

   The graphics card decodes when it can (VA-API, on the one that draws):
   the frames stay in its memory and go to the renderer as DMA-BUFs. Else
   the processor does, scaled to RGBA no larger than 1080p, and the renderer
   uploads them.

   The poster frame (a second in, or the first) stands for it where a still
   is needed: the wallpaper's palette, transition and frost, the picker. */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#define MAX_WIDTH 1920
#define MAX_HEIGHT 1080
#define IDLE_SECONDS 0.5 /* Not drawn this long: paused. */

struct video {
    char *path;
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    bool quit;
    int width, height;     /* Its frames', once known. */
    unsigned char *frame;  /* The newest, RGBA, when the processor decodes. */
    AVFrame *card, *shown; /* Or in the card's memory, and the one the renderer had last: its
                              surface isn't decoded into again while it may still be read. */
    bool no_card;          /* The renderer can't draw from the card's memory. */
    bool fresh;            /* Not handed to the renderer yet. */
    bool in_card;          /* The newest is in the card's memory. */
    uint64_t serial;       /* Counts the frames. */
    double drawn;          /* When the renderer last asked. */
    bool failed;
};

/* Frames that came since the loop looked. */
static int wake_fd = -1;

int video_fd(void)
{
    if (wake_fd < 0)
        wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    return wake_fd;
}

bool video_came(void)
{
    uint64_t count;
    return wake_fd >= 0 && read(wake_fd, &count, sizeof count) == sizeof count;
}

static void wake_loop(void)
{
    uint64_t one = 1;
    if (wake_fd >= 0 && write(wake_fd, &one, sizeof one) < 0)
        return; /* Full: it's awake as it is. */
}

static double clock_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

bool video_is(const char *path)
{
    const char *dot = path ? strrchr(path, '.') : NULL;
    if (!dot)
        return false;
    static const char *const extensions[] = {".mp4", ".webm", ".mkv", ".mov", ".m4v", ".avi", ".gif"};
    for (size_t i = 0; i < sizeof extensions / sizeof *extensions; ++i) {
        if (strcasecmp(dot, extensions[i]) == 0)
            return true;
    }
    return false;
}

/* The size a frame is scaled to: its own, no larger than 1080p. */
static void fitted(int w, int h, int *fw, int *fh)
{
    double k = 1;
    if (w > MAX_WIDTH)
        k = (double)MAX_WIDTH / w;
    if (h * k > MAX_HEIGHT)
        k = (double)MAX_HEIGHT / h;
    *fw = (int)(w * k) & ~1;
    *fh = (int)(h * k) & ~1;
    if (*fw < 2)
        *fw = 2;
    if (*fh < 2)
        *fh = 2;
}

/* A file open for decoding: its container, its video stream and decoder. */
struct source {
    AVFormatContext *format;
    AVCodecContext *codec;
    int stream;
    struct SwsContext *scale;
    AVPacket *packet;
    AVFrame *frame;
    AVBufferRef *card; /* VA-API's device, when the card decodes. */
    int width, height; /* Scaled to. */
};

/* A card's decoder is set up from this, when the stream is one it knows. */
static enum AVPixelFormat choose_format(AVCodecContext *codec, const enum AVPixelFormat *formats)
{
    for (const enum AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (*f == AV_PIX_FMT_VAAPI)
            return *f;
    codec->extra_hw_frames = 0;
    return avcodec_default_get_format(codec, formats);
}

static void source_close(struct source *s)
{
    sws_freeContext(s->scale);
    av_frame_free(&s->frame);
    av_packet_free(&s->packet);
    avcodec_free_context(&s->codec);
    av_buffer_unref(&s->card);
    avformat_close_input(&s->format);
    *s = (struct source){0};
}

/* card: decoded by the graphics card, when it can. */
static bool source_open(struct source *s, const char *path, bool card, char *error, size_t size)
{
    /* What fails is said here; FFmpeg's own lines are of no use to who reads them. */
    av_log_set_level(AV_LOG_FATAL);
    *s = (struct source){.stream = -1};
    if (avformat_open_input(&s->format, path, NULL, NULL) < 0) {
        snprintf(error, size, "can't open it");
        return false;
    }
    const AVCodec *decoder = NULL;
    if (avformat_find_stream_info(s->format, NULL) < 0 ||
        (s->stream = av_find_best_stream(s->format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0)) < 0 || !decoder) {
        snprintf(error, size, "no video in it");
        source_close(s);
        return false;
    }
    if (card) {
        /* FFmpeg's own decoders are the ones a card can take over: for AV1 it
           prefers dav1d, which is faster but isn't. */
        if (decoder->id == AV_CODEC_ID_AV1 && strcmp(decoder->name, "av1") != 0)
            decoder = avcodec_find_decoder_by_name("av1");
        bool can = false;
        const AVCodecHWConfig *config;
        for (int i = 0; decoder && !can && (config = avcodec_get_hw_config(decoder, i)); ++i)
            can = config->device_type == AV_HWDEVICE_TYPE_VAAPI &&
                  (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX);
        if (!can || av_hwdevice_ctx_create(&s->card, AV_HWDEVICE_TYPE_VAAPI, render_node(), NULL, 0) < 0) {
            source_close(s);
            return source_open(s, path, false, error, size);
        }
    }
    s->codec = avcodec_alloc_context3(decoder);
    if (!s->codec ||
        avcodec_parameters_to_context(s->codec, s->format->streams[s->stream]->codecpar) < 0) {
        snprintf(error, size, "can't decode it");
        source_close(s);
        return false;
    }
    s->codec->thread_count = s->card ? 1 : 2;
    if (s->card) {
        s->codec->hw_device_ctx = av_buffer_ref(s->card);
        s->codec->get_format = choose_format;
        s->codec->extra_hw_frames = 2 + VIDEO_HELD; /* The renderer's, the one waiting, the compositor's. */
    }
    if (avcodec_open2(s->codec, decoder, NULL) < 0) {
        snprintf(error, size, "can't decode %s", decoder->name);
        source_close(s);
        return false;
    }
    s->packet = av_packet_alloc();
    s->frame = av_frame_alloc();
    if (!s->packet || !s->frame || s->codec->width <= 0 || s->codec->height <= 0) {
        snprintf(error, size, "can't decode it");
        source_close(s);
        return false;
    }
    fitted(s->codec->width, s->codec->height, &s->width, &s->height);
    /* Only the video: nothing else is read off the file. */
    for (unsigned i = 0; i < s->format->nb_streams; ++i)
        s->format->streams[i]->discard = (int)i == s->stream ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    return true;
}

/* The next frame into s->frame: 1, 0 at the end, -1 on an error. */
static int source_next(struct source *s)
{
    for (;;) {
        int got = avcodec_receive_frame(s->codec, s->frame);
        if (got == 0)
            return 1;
        if (got == AVERROR_EOF)
            return 0;
        if (got != AVERROR(EAGAIN))
            return -1;
        int read = av_read_frame(s->format, s->packet);
        if (read < 0) {
            avcodec_send_packet(s->codec, NULL); /* Drain what's left. */
            continue;
        }
        if (s->packet->stream_index == s->stream)
            avcodec_send_packet(s->codec, s->packet);
        av_packet_unref(s->packet);
    }
}

static bool source_rewind(struct source *s)
{
    if (av_seek_frame(s->format, s->stream, 0, AVSEEK_FLAG_BACKWARD) < 0 &&
        avformat_seek_file(s->format, -1, INT64_MIN, 0, 0, 0) < 0)
        return false;
    avcodec_flush_buffers(s->codec);
    return true;
}

/* What a frame's colours are by: 601, 709 or 2020. Unmarked, it goes by size,
   as players have it. */
static int colours_of(const AVFrame *frame)
{
    switch (frame->colorspace) {
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: return 2020;
    case AVCOL_SPC_BT709: return 709;
    case AVCOL_SPC_UNSPECIFIED: return frame->height >= 720 ? 709 : 601;
    default: return 601;
    }
}

/* s->frame as RGBA into pixels (s->width × s->height × 4), alpha 255. */
static bool source_scale(struct source *s, unsigned char *pixels)
{
    struct SwsContext *before = s->scale;
    s->scale = sws_getCachedContext(s->scale, s->frame->width, s->frame->height, s->frame->format, s->width,
                                    s->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
    if (!s->scale)
        return false;
    const AVPixFmtDescriptor *kind = av_pix_fmt_desc_get(s->frame->format);
    if (s->scale != before && kind && !(kind->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL))) {
        int colours = colours_of(s->frame);
        sws_setColorspaceDetails(s->scale,
                                 sws_getCoefficients(colours == 709    ? SWS_CS_ITU709
                                                     : colours == 2020 ? SWS_CS_BT2020
                                                                       : SWS_CS_ITU601),
                                 s->frame->color_range == AVCOL_RANGE_JPEG, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0,
                                 1 << 16, 1 << 16);
    }
    uint8_t *planes[4] = {pixels};
    int strides[4] = {s->width * 4};
    sws_scale(s->scale, (const uint8_t *const *)s->frame->data, s->frame->linesize, 0, s->frame->height, planes,
              strides);
    return true;
}

static double frame_seconds(const struct source *s)
{
    int64_t pts = s->frame->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE)
        return -1;
    return (double)pts * av_q2d(s->format->streams[s->stream]->time_base);
}

/* The poster frame */

bool video_poster(const char *path, unsigned char **out, int *width, int *height, size_t max_bytes, char *error,
                  size_t size)
{
    struct source s;
    if (!source_open(&s, path, false, error, size))
        return false;
    /* A second in, if it lasts that long: past a fade from black. */
    double length = s.format->duration > 0 ? (double)s.format->duration / AV_TIME_BASE : 0;
    int64_t at = length >= 1.5 ? (int64_t)(1.0 / av_q2d(s.format->streams[s.stream]->time_base)) : 0;
    if (at)
        av_seek_frame(s.format, s.stream, at, AVSEEK_FLAG_BACKWARD);
    bool got = false;
    while (source_next(&s) == 1) {
        got = true;
        if (!at || frame_seconds(&s) >= 1.0 - 1e-3)
            break;
    }
    while ((size_t)s.width * (size_t)s.height * 4 > max_bytes && s.width > 64) {
        s.width = (s.width / 2) & ~1;
        s.height = (s.height / 2) & ~1;
    }
    unsigned char *pixels = got ? malloc((size_t)s.width * (size_t)s.height * 4) : NULL;
    if (!pixels || !source_scale(&s, pixels)) {
        free(pixels);
        snprintf(error, size, got ? "can't scale its frame" : "no frame in it");
        source_close(&s);
        return false;
    }
    *out = pixels;
    *width = s.width;
    *height = s.height;
    source_close(&s);
    return true;
}

/* Playing */

/* s->frame, in the card's memory, as DMA-BUFs; NULL when it can't be. */
static AVFrame *card_frame(const struct source *s)
{
    AVFrame *out = av_frame_alloc();
    if (!out)
        return NULL;
    out->format = AV_PIX_FMT_DRM_PRIME;
    /* It waits until the frame is decoded. */
    if (av_hwframe_map(out, s->frame, AV_HWFRAME_MAP_READ | AV_HWFRAME_MAP_DIRECT) < 0 ||
        av_frame_copy_props(out, s->frame) < 0) {
        av_frame_free(&out);
        return NULL;
    }
    out->width = s->frame->width;
    out->height = s->frame->height;
    return out;
}

/* The card's frame brought to the processor's memory, for source_scale. */
static bool card_fetch(struct source *s)
{
    AVFrame *plain = av_frame_alloc();
    bool ok = plain && av_hwframe_transfer_data(plain, s->frame, 0) >= 0 && av_frame_copy_props(plain, s->frame) >= 0;
    if (ok) {
        av_frame_unref(s->frame);
        av_frame_move_ref(s->frame, plain);
    }
    av_frame_free(&plain);
    return ok;
}

static void *play(void *data)
{
    struct video *v = data;
    struct source s;
    char error[256];
    if (!source_open(&s, v->path, true, error, sizeof error)) {
        fprintf(stderr, "callia-picker: %s: %s\n", v->path, error);
        pthread_mutex_lock(&v->lock);
        v->failed = true;
        pthread_mutex_unlock(&v->lock);
        return NULL;
    }
    size_t bytes = (size_t)s.width * (size_t)s.height * 4;
    unsigned char *pixels = NULL; /* Made once the processor has a frame to scale. */
    AVRational rate = s.format->streams[s.stream]->avg_frame_rate;
    double each = rate.num > 0 && rate.den > 0 ? 1 / av_q2d(rate) : 1.0 / 30;
    /* Frame times against the clock: start is when the loop's zero is due;
       first the file's own time of its first frame. */
    double start = clock_now(), last = 0, first = -1;
    bool any = false;
    for (;;) {
        pthread_mutex_lock(&v->lock);
        /* Paused while nobody draws it. */
        while (!v->quit && clock_now() - v->drawn > IDLE_SECONDS) {
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_sec += 2; /* Drawing it again wakes it. */
            pthread_cond_timedwait(&v->wake, &v->lock, &until);
            start = clock_now() - last; /* Carry on from where it was. */
        }
        bool quit = v->quit, no_card = v->no_card;
        pthread_mutex_unlock(&v->lock);
        if (quit)
            break;
        int got = source_next(&s);
        if (got <= 0 && !any && s.card) {
            /* The card wouldn't after all. */
            source_close(&s);
            if (!source_open(&s, v->path, false, error, sizeof error))
                break;
            continue;
        }
        if (got == 0) {
            if (!any || !source_rewind(&s))
                break;
            /* The first frame is due when the last one's time is over. */
            start += last + each;
            if (clock_now() - start > 0.25)
                start = clock_now();
            last = 0;
            first = -1;
            any = false;
            continue;
        }
        if (got < 0)
            break;
        any = true;
        double t = frame_seconds(&s);
        if (t >= 0 && first < 0)
            first = t;
        t = t < 0 ? last + each : t - first;
        if (t < 0)
            t = last;
        last = t;
        AVFrame *card = NULL;
        if (s.frame->format == AV_PIX_FMT_VAAPI) {
            if (!no_card && !(card = card_frame(&s)))
                no_card = true;
            if (!card && !card_fetch(&s))
                break;
        }
        if (!card) {
            if (!pixels && !(pixels = malloc(bytes)))
                break;
            if (!source_scale(&s, pixels))
                break;
        }
        /* Wait until it's due; late, show it at once. */
        double wait = start + t - clock_now();
        if (wait > 1.0 || wait < -0.5) { /* A jump in the timestamps, or far behind: start again from here. */
            start = clock_now() - t;
            wait = 0;
        }
        if (wait > 0) {
            struct timespec pause = {(time_t)wait, (long)((wait - (time_t)wait) * 1e9)};
            nanosleep(&pause, NULL);
        }
        pthread_mutex_lock(&v->lock);
        av_frame_free(&v->card);
        if (card) {
            v->card = card;
            v->width = card->width;
            v->height = card->height;
        } else {
            unsigned char *before = v->frame;
            v->frame = pixels;
            pixels = before;
            v->width = s.width;
            v->height = s.height;
        }
        v->fresh = true;
        v->in_card = card != NULL;
        ++v->serial;
        pthread_mutex_unlock(&v->lock);
        wake_loop();
    }
    pthread_mutex_lock(&v->lock);
    if (!v->quit && !v->width)
        v->failed = true;
    pthread_mutex_unlock(&v->lock);
    free(pixels);
    source_close(&s);
    return NULL;
}

struct video *video_open(const char *path)
{
    struct video *v = calloc(1, sizeof *v);
    if (!v)
        return NULL;
    v->path = strdup(path);
    v->drawn = clock_now();
    pthread_mutex_init(&v->lock, NULL);
    pthread_cond_init(&v->wake, NULL);
    if (!v->path || pthread_create(&v->thread, NULL, play, v) != 0) {
        free(v->path);
        free(v);
        return NULL;
    }
    return v;
}

void video_close(struct video *v)
{
    if (!v)
        return;
    pthread_mutex_lock(&v->lock);
    v->quit = true;
    pthread_cond_signal(&v->wake);
    pthread_mutex_unlock(&v->lock);
    pthread_join(v->thread, NULL);
    pthread_mutex_destroy(&v->lock);
    pthread_cond_destroy(&v->wake);
    free(v->frame);
    av_frame_free(&v->card);
    av_frame_free(&v->shown);
    free(v->path);
    free(v);
}

/* A frame in the card's memory as its planes; false for one laid out in a
   way the renderer isn't told of. */
static bool card_planes(const AVFrame *frame, struct video_frame *out)
{
    const AVDRMFrameDescriptor *drm = (const void *)frame->data[0];
    if (drm->nb_layers != 2) /* Lightness, and colour at half its size. */
        return false;
    for (int i = 0; i < 2; ++i) {
        const AVDRMLayerDescriptor *layer = &drm->layers[i];
        if (layer->nb_planes != 1)
            return false;
        const AVDRMObjectDescriptor *object = &drm->objects[layer->planes[0].object_index];
        out->planes[i].fd = object->fd;
        out->planes[i].modifier = object->format_modifier;
        out->planes[i].fourcc = layer->format;
        out->planes[i].offset = (int)layer->planes[0].offset;
        out->planes[i].pitch = (int)layer->planes[0].pitch;
    }
    out->full_range = frame->color_range == AVCOL_RANGE_JPEG;
    out->colours = colours_of(frame);
    return true;
}

/* The renderer drawing it: a new frame, if there is one, through upload
   (called with the lock held), which says whether it could take it. Returns
   false while it has no size yet or has failed. Without upload only its size
   is asked for, which doesn't keep it playing. */
bool video_take(struct video *v, int *width, int *height, bool (*upload)(void *data, const struct video_frame *frame),
                void *data)
{
    pthread_mutex_lock(&v->lock);
    if (upload) {
        bool was_idle = clock_now() - v->drawn > IDLE_SECONDS;
        v->drawn = clock_now();
        if (was_idle)
            pthread_cond_signal(&v->wake);
    }
    bool ok = !v->failed && v->width > 0 && (v->frame || v->card || v->shown);
    if (ok) {
        *width = v->width;
        *height = v->height;
        if (v->fresh && upload) {
            struct video_frame frame = {.width = v->width, .height = v->height};
            if (v->card) {
                if (!v->no_card && card_planes(v->card, &frame) && upload(data, &frame)) {
                    av_frame_free(&v->shown);
                    v->shown = v->card;
                    v->card = NULL;
                } else {
                    v->no_card = true; /* The next ones come as pixels. */
                }
            } else if (v->frame) {
                frame.pixels = v->frame;
                upload(data, &frame);
            }
            v->fresh = false;
        }
    }
    pthread_mutex_unlock(&v->lock);
    return ok;
}

/* The newest frame, in the card's memory, kept from being decoded into again
   until video_let_go; asking keeps it playing. At most VIDEO_HELD at once.
   NULL with none yet (*serial isn't 0) or for pixels (it is). */
void *video_hold(struct video *v, struct video_frame *out, uint64_t *serial)
{
    pthread_mutex_lock(&v->lock);
    double now = clock_now();
    if (now - v->drawn > IDLE_SECONDS)
        pthread_cond_signal(&v->wake);
    v->drawn = now;
    *serial = v->serial && !v->in_card ? 0 : v->serial + !v->serial;
    const AVFrame *newest = !v->in_card ? NULL : v->card ? v->card : v->shown;
    AVFrame *held = newest ? av_frame_clone(newest) : NULL;
    pthread_mutex_unlock(&v->lock);
    *out = (struct video_frame){0};
    if (held) {
        out->width = held->width, out->height = held->height;
        if (!card_planes(held, out)) {
            av_frame_free(&held);
            *serial = 0;
        }
    }
    return held;
}

void video_let_go(void *frame)
{
    AVFrame *held = frame;
    av_frame_free(&held);
}

bool video_failed(struct video *v)
{
    pthread_mutex_lock(&v->lock);
    bool failed = v->failed;
    pthread_mutex_unlock(&v->lock);
    return failed;
}
