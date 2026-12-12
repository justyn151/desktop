/* Videos as images: an Image whose path is a video (MP4, WebM, MKV, MOV, an
   animated GIF) plays it, muted and looping, so the wallpaper and anything
   else drawing an Image can move. FFmpeg's libraries decode on a thread of
   the video's own, paced by the frames' timestamps (a 24 fps clip doesn't
   run fast on a 144 Hz screen), scaled to RGBA no larger than 1080p, and
   the newest frame is handed to the renderer, which uploads it when it next
   draws. At the end it seeks back to the start and carries on. Nobody
   drawing it for half a second (covered, hidden, gone) pauses it.

   The poster frame (a second in, or the first) stands for it where a still
   is needed: the wallpaper's palette, transition and frost, the picker.

   Decoding is on the CPU for now; VA-API with the frames kept on the GPU
   is to come (intel-media-driver). */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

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
    unsigned char *frame;  /* The newest, RGBA. */
    bool fresh;            /* Not handed to the renderer yet. */
    double drawn;          /* When the renderer last asked. */
    bool failed;
};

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
    int width, height; /* Scaled to. */
};

static void source_close(struct source *s)
{
    sws_freeContext(s->scale);
    av_frame_free(&s->frame);
    av_packet_free(&s->packet);
    avcodec_free_context(&s->codec);
    avformat_close_input(&s->format);
    *s = (struct source){0};
}

static bool source_open(struct source *s, const char *path, char *error, size_t size)
{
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
    s->codec = avcodec_alloc_context3(decoder);
    if (!s->codec ||
        avcodec_parameters_to_context(s->codec, s->format->streams[s->stream]->codecpar) < 0) {
        snprintf(error, size, "can't decode it");
        source_close(s);
        return false;
    }
    s->codec->thread_count = 2;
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

/* s->frame as RGBA into pixels (s->width × s->height × 4), alpha 255. */
static bool source_scale(struct source *s, unsigned char *pixels)
{
    s->scale = sws_getCachedContext(s->scale, s->frame->width, s->frame->height, s->frame->format, s->width,
                                    s->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
    if (!s->scale)
        return false;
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
    if (!source_open(&s, path, error, size))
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

static void *play(void *data)
{
    struct video *v = data;
    struct source s;
    char error[256];
    if (!source_open(&s, v->path, error, sizeof error)) {
        fprintf(stderr, "callia-picker: %s: %s\n", v->path, error);
        pthread_mutex_lock(&v->lock);
        v->failed = true;
        pthread_mutex_unlock(&v->lock);
        return NULL;
    }
    size_t bytes = (size_t)s.width * (size_t)s.height * 4;
    unsigned char *pixels = malloc(bytes);
    pthread_mutex_lock(&v->lock);
    v->width = s.width;
    v->height = s.height;
    v->frame = calloc(1, bytes);
    pthread_mutex_unlock(&v->lock);
    /* Frame times against the clock: start is when the loop's zero is due. */
    double start = clock_now(), last = 0;
    while (pixels && v->frame) {
        pthread_mutex_lock(&v->lock);
        /* Paused while nobody draws it. */
        while (!v->quit && clock_now() - v->drawn > IDLE_SECONDS) {
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_nsec += 200 * 1000000L;
            if (until.tv_nsec >= 1000000000L)
                until.tv_sec++, until.tv_nsec -= 1000000000L;
            pthread_cond_timedwait(&v->wake, &v->lock, &until);
            start = clock_now() - last; /* Carry on from where it was. */
        }
        bool quit = v->quit;
        pthread_mutex_unlock(&v->lock);
        if (quit)
            break;
        int got = source_next(&s);
        if (got == 0) {
            if (!source_rewind(&s))
                break;
            start = clock_now();
            last = 0;
            continue;
        }
        if (got < 0)
            break;
        double t = frame_seconds(&s);
        if (t < 0)
            t = last + 1.0 / 30;
        last = t;
        if (!source_scale(&s, pixels))
            break;
        /* Wait until it's due; late, show it at once. */
        double wait = start + t - clock_now();
        if (wait > 1.0) { /* A jump in the timestamps: start again from here. */
            start = clock_now() - t;
            wait = 0;
        }
        if (wait > 0) {
            struct timespec pause = {(time_t)wait, (long)((wait - (time_t)wait) * 1e9)};
            nanosleep(&pause, NULL);
        }
        pthread_mutex_lock(&v->lock);
        memcpy(v->frame, pixels, bytes);
        v->fresh = true;
        pthread_mutex_unlock(&v->lock);
    }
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
    free(v->path);
    free(v);
}

/* The renderer drawing it: a new frame, if there is one, through upload
   (called with the lock held, the pixels RGBA, width × height). Returns
   false while it has no size yet or has failed. */
bool video_take(struct video *v, int *width, int *height,
                void (*upload)(void *data, const unsigned char *pixels, int width, int height), void *data)
{
    pthread_mutex_lock(&v->lock);
    bool was_idle = clock_now() - v->drawn > IDLE_SECONDS;
    v->drawn = clock_now();
    if (was_idle)
        pthread_cond_signal(&v->wake);
    bool ok = !v->failed && v->width > 0 && v->frame;
    if (ok) {
        *width = v->width;
        *height = v->height;
        if (v->fresh && upload) {
            upload(data, v->frame, v->width, v->height);
            v->fresh = false;
        }
    }
    pthread_mutex_unlock(&v->lock);
    return ok;
}

bool video_failed(struct video *v)
{
    pthread_mutex_lock(&v->lock);
    bool failed = v->failed;
    pthread_mutex_unlock(&v->lock);
    return failed;
}
