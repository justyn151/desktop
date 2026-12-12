/* fs: the filesystem for apps, loaded by require "fs" and only in an app's
   process (the shell never loads it). The slow parts run on two worker
   threads, and what they find comes back to the bindings that asked:

   - folders, read and kept (the last 16) with an inotify watch each, so a
     change reads the folder again; the listing and natural order from
     files.c, with their checks
   - thumbnails of images, in the freedesktop cache (~/.cache/thumbnails,
     shared with other apps), made by the same code as files.c's
   - folder sizes, summed on a thread of their own without crossing into
     other drives, as files' sizer did
   - the drives mounted, followed through /proc/self/mountinfo

     fs.generation(path)   a number that changes when the folder does, or
                           nil while it's first read (it's asked for then)
     fs.list(path)         { path, error, generation, entries = { ... } },
                           or nil while it's read; entries sorted folders
                           first, then naturally by name: each { name, dir,
                           link, broken, hidden, exec, size, mtime, mode }
     fs.thumbnail(path, size, mtime)
                           an image's name for Image, about size pixels;
                           nil while it's made, false when it can't be
     fs.size(path)         { bytes, files, folders } under a folder, or nil
                           while they're counted
     fs.mounts()           the drives mounted where removable ones go:
                           { path, name, device, type }
     fs.usage(path)        { total, free } of the filesystem path is on
     fs.stat(path)         { dir, link, target, size, mtime, atime, ctime,
                           mode, owner, group, exec }, or nil and why
     fs.make(folder, name, "folder" or "file")
                           a new one, its name numbered if taken ("name 2");
                           the name, or nil and why
     fs.apps(path)         the applications for it, the default first:
                           { id, name }
     fs.open(path [, id])  in its default application (or that one); true,
                           or nil and why
     fs.less(a, b)         natural order of two names: "file2" < "file10"
     fs.mime(path)         its MIME type
     fs.home()             $HOME
     fs.parent(path)       the folder it's in, "/" for "/"
     fs.normal(path)       ~ expanded, . and .. and doubled slashes gone */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"
#include "modules/fs.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <lauxlib.h>
#include <lua.h>
#include <math.h>
#include <png.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <setjmp.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define KEPT 16          /* Folders kept read and watched; the least used go first. */
#define SETTLE 0.08      /* After a change, wait this long for more before reading again. */
#define WATCH_MASK (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB | \
                    IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR)
#define THUMBS_KEPT 400  /* Thumbnails kept as images; the least drawn go first. */
#define SIZES_KEPT 512   /* Folder sizes remembered. */
#define SIZE_STALE 30.0  /* A size this old is counted again when it's asked for. */
#define SIZE_YIELD 2.0   /* A count running this long gives way to newer ones, and goes on after them. */
#define MOUNTS_MAX 64

struct entry {
    char *name;
    long long size;
    double mtime;
    unsigned mode;
    bool dir, link, broken, hidden, exec;
};

struct listing {
    struct entry *entries;
    size_t count, capacity;
    int error; /* errno, 0 when read. */
};

struct folder {
    char *path;
    struct listing listing;
    unsigned generation; /* 0 until first read. */
    double used;
    int wd;              /* Its inotify watch, or -1. */
    bool queued;         /* A read is on its way. */
    bool again;          /* Changed while it was being read. */
    double due;          /* A read waits for changes to settle until then, or 0. */
};

/* An RGBA8 image, premultiplied. */
struct rgba {
    int width, height;
    unsigned char *pixels;
};

struct thumb {
    char *path;
    int size;            /* The bucket asked for. */
    long long mtime;
    char name[48];       /* Its image's, once made. */
    bool queued, ready, failed;
    double used;
};

struct size_count {
    char *path;
    long long bytes, files, folders;
    bool queued, known;
    double counted;      /* When it was last finished. */
};

enum job_kind { JOB_LIST, JOB_THUMB, JOB_SIZE };

struct job {
    struct job *next;
    enum job_kind kind;
    char *path;
    double queued_at;
    /* JOB_LIST */
    struct listing listing;
    /* JOB_THUMB */
    int size;
    long long mtime, file_size;
    struct rgba image;
    bool ok;
    /* JOB_SIZE */
    long long bytes, files, folders;
    bool complete;
};

struct mount {
    char *path, *device, *type;
};

static struct {
    struct folder folders[KEPT];
    struct thumb *thumbs;
    size_t thumb_count;
    unsigned thumb_serial;
    struct size_count sizes[SIZES_KEPT];
    struct mount mounts[MOUNTS_MAX];
    size_t mount_count;
    bool mounts_read;
    int mounts_fd;
    int inotify;
    int done_fd; /* eventfd: a worker finished a job. */
    pthread_t lister, sizer;
    bool started, stopping;
    pthread_mutex_t lock;
    pthread_cond_t wake, wake_sizer;
    struct job *lists, *thumb_jobs, *size_jobs, *done;
    _Atomic int size_waiting; /* Size jobs queued, for a long count to give way. */
    char *thumbs_dir;
    DeskApps apps;
    bool apps_loaded;
    bool synchronous; /* --snapshot: read in place, there's no loop. */
} fs = {.inotify = -1, .done_fd = -1, .mounts_fd = -1, .lock = PTHREAD_MUTEX_INITIALIZER,
        .wake = PTHREAD_COND_INITIALIZER, .wake_sizer = PTHREAD_COND_INITIALIZER};

/* The most an image may decode to while making its thumbnail. */
static const size_t thumb_max_bytes = 256u << 20;

static const struct {
    const char *name;
    int size;
} thumb_classes[] = {{"normal", 128}, {"large", 256}, {"x-large", 512}, {"xx-large", 1024}};

/* Natural order, case-insensitive: "file2" before "file10", "Apple" next to
   "apple". Letters fold by ASCII case only and otherwise compare by code
   point; ties fall back to the bytes so the order is total. */
static int natural_compare(const char *a, const char *b)
{
    const char *a_end = a + strlen(a), *b_end = b + strlen(b);
    const char *x = a, *y = b;
    while (x < a_end && y < b_end) {
        if (isdigit((unsigned char)*x) && isdigit((unsigned char)*y)) {
            while (*x == '0' && isdigit((unsigned char)x[1]))
                ++x;
            while (*y == '0' && isdigit((unsigned char)y[1]))
                ++y;
            const char *x_start = x, *y_start = y;
            while (isdigit((unsigned char)*x))
                ++x;
            while (isdigit((unsigned char)*y))
                ++y;
            ptrdiff_t x_length = x - x_start, y_length = y - y_start;
            if (x_length != y_length)
                return x_length < y_length ? -1 : 1;
            int order = memcmp(x_start, y_start, (size_t)x_length);
            if (order)
                return order;
            continue;
        }
        uint32_t cx = desk_utf8_next(&x, a_end), cy = desk_utf8_next(&y, b_end);
        if (cx < 0x80)
            cx = (uint32_t)tolower((int)cx);
        if (cy < 0x80)
            cy = (uint32_t)tolower((int)cy);
        if (cx != cy)
            return cx < cy ? -1 : 1;
    }
    if (x < a_end || y < b_end)
        return x < a_end ? 1 : -1;
    return strcmp(a, b);
}

static int entry_order(const void *left, const void *right)
{
    const struct entry *a = left, *b = right;
    if (a->dir != b->dir)
        return a->dir ? -1 : 1;
    return natural_compare(a->name, b->name);
}

static void listing_free(struct listing *listing)
{
    for (size_t i = 0; i < listing->count; ++i)
        free(listing->entries[i].name);
    free(listing->entries);
    *listing = (struct listing){0};
}

/* From fstatat relative to the folder, so a long path or a rename of the
   folder while reading can't confuse it. A link is its target's size and
   kind; a broken one stays a link. */
static void entry_stat(int directory, struct entry *entry, unsigned char type)
{
    struct stat info;
    if (fstatat(directory, entry->name, &info, AT_SYMLINK_NOFOLLOW) != 0) {
        /* A readable folder without search permission: the name and type. */
        entry->dir = type == DT_DIR;
        entry->link = type == DT_LNK;
        entry->mode = type == DT_DIR ? S_IFDIR : type == DT_LNK ? S_IFLNK : S_IFREG;
        return;
    }
    entry->mode = info.st_mode;
    entry->size = info.st_size;
    entry->mtime = (double)info.st_mtim.tv_sec + info.st_mtim.tv_nsec / 1e9;
    if (S_ISLNK(info.st_mode)) {
        entry->link = true;
        struct stat target;
        if (fstatat(directory, entry->name, &target, 0) != 0) {
            entry->broken = true;
            return;
        }
        info = target;
        entry->size = target.st_size;
    }
    entry->dir = S_ISDIR(info.st_mode);
    entry->exec = S_ISREG(info.st_mode) && (info.st_mode & 0111);
}

/* Read a folder. Return 0, or an errno value with an empty listing that
   carries it, as for a folder without read permission. */
static int listing_read(struct listing *listing, const char *path)
{
    *listing = (struct listing){0};
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *directory = fd >= 0 ? fdopendir(fd) : NULL;
    if (!directory) {
        listing->error = errno;
        if (fd >= 0)
            close(fd);
        return listing->error;
    }
    struct dirent *item;
    errno = 0;
    while ((item = readdir(directory))) {
        const char *name = item->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            continue;
        if (listing->count == listing->capacity) {
            size_t capacity = listing->capacity ? listing->capacity * 2 : 64;
            struct entry *entries = realloc(listing->entries, capacity * sizeof *entries);
            if (!entries) {
                errno = ENOMEM;
                break;
            }
            listing->entries = entries;
            listing->capacity = capacity;
        }
        struct entry *entry = &listing->entries[listing->count];
        *entry = (struct entry){.name = strdup(name), .hidden = name[0] == '.'};
        if (!entry->name) {
            errno = ENOMEM;
            break;
        }
        entry_stat(dirfd(directory), entry, item->d_type);
        listing->count++;
        errno = 0;
    }
    int error = errno;
    closedir(directory);
    if (error) {
        listing_free(listing);
        listing->error = error;
        return error;
    }
    if (listing->count)
        qsort(listing->entries, listing->count, sizeof *listing->entries, entry_order);
    return 0;
}

/* From files.c: path_uri, MD5, and the thumbnail cache. */
/* file:// and the path with everything but unreserved characters and /
   percent-encoded. */
char *fs_path_uri(const char *path)
{
    size_t length = strlen(path);
    char *uri = malloc(7 + 3 * length + 1);
    if (!uri)
        return NULL;
    char *out = uri + sprintf(uri, "file://");
    for (const unsigned char *at = (const unsigned char *)path; *at; ++at) {
        /* What GLib leaves as is, so the URI (and a thumbnail's name, its
           MD5) is the same as GTK's. */
        if (isalnum(*at) || strchr("!$&'()*+,-./:=@_~", *at))
            *out++ = (char)*at;
        else
            out += sprintf(out, "%%%02X", *at);
    }
    *out = 0;
    return uri;
}

/* Call each(path, label, data) for each bookmark; label may be NULL. */


/* MD5 (RFC 1321), for the cache's file names. */
static void md5_hex(const char *text, char out[33])
{
    static const uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
    };
    static const unsigned char shifts[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    size_t length = strlen(text), total = (length + 8) / 64 * 64 + 64;
    unsigned char *message = calloc(total, 1);
    if (!message) {
        out[0] = 0;
        return;
    }
    memcpy(message, text, length);
    message[length] = 0x80;
    uint64_t bits = (uint64_t)length * 8;
    for (int i = 0; i < 8; ++i)
        message[total - 8 + i] = (unsigned char)(bits >> (8 * i));
    for (size_t chunk = 0; chunk < total; chunk += 64) {
        uint32_t w[16];
        for (int i = 0; i < 16; ++i) {
            const unsigned char *b = message + chunk + 4 * i;
            w[i] = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) % 16;
            }
            uint32_t sum = a + f + k[i] + w[g];
            int s = shifts[(i / 16) * 4 + i % 4];
            a = d;
            d = c;
            c = b;
            b += (sum << s) | (sum >> (32 - s));
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }
    free(message);
    for (int i = 0; i < 16; ++i)
        sprintf(out + 2 * i, "%02x", (h[i / 4] >> (8 * (i % 4))) & 0xff);
}


/* Shrink to fit a box of size, never enlarging, averaging the source
   pixels each covers. */
static bool rgba_fit(const struct rgba *source, int size, struct rgba *out)
{
    double scale = fmin(1, fmin((double)size / source->width, (double)size / source->height));
    int width = (int)fmax(1, lround(source->width * scale)), height = (int)fmax(1, lround(source->height * scale));
    out->width = width;
    out->height = height;
    out->pixels = malloc((size_t)width * (size_t)height * 4);
    if (!out->pixels)
        return false;
    for (int y = 0; y < height; ++y) {
        int y0 = (int)((long long)y * source->height / height), y1 = (int)((long long)(y + 1) * source->height / height);
        if (y1 <= y0)
            y1 = y0 + 1;
        for (int x = 0; x < width; ++x) {
            int x0 = (int)((long long)x * source->width / width), x1 = (int)((long long)(x + 1) * source->width / width);
            if (x1 <= x0)
                x1 = x0 + 1;
            unsigned long sum[4] = {0};
            for (int sy = y0; sy < y1; ++sy) {
                const unsigned char *p = source->pixels + ((size_t)sy * (size_t)source->width + (size_t)x0) * 4;
                for (int sx = x0; sx < x1; ++sx, p += 4) {
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                    sum[3] += p[3];
                }
            }
            unsigned long count = (unsigned long)(y1 - y0) * (unsigned long)(x1 - x0);
            unsigned char *o = out->pixels + ((size_t)y * (size_t)width + (size_t)x) * 4;
            for (int c = 0; c < 4; ++c)
                o[c] = (unsigned char)((sum[c] + count / 2) / count);
        }
    }
    return true;
}

/* Turn an image stored as EXIF orientation (2–8) says into upright. */
static bool rgba_orient(struct rgba *image, int orientation)
{
    if (orientation < 2 || orientation > 8)
        return true;
    int w = image->width, h = image->height;
    bool swap = orientation >= 5;
    int ow = swap ? h : w, oh = swap ? w : h;
    unsigned char *pixels = malloc((size_t)ow * (size_t)oh * 4);
    if (!pixels)
        return false;
    for (int y = 0; y < oh; ++y) {
        for (int x = 0; x < ow; ++x) {
            int sx, sy;
            switch (orientation) {
            case 2: sx = w - 1 - x; sy = y; break;
            case 3: sx = w - 1 - x; sy = h - 1 - y; break;
            case 4: sx = x; sy = h - 1 - y; break;
            case 5: sx = y; sy = x; break;
            case 6: sx = y; sy = h - 1 - x; break;
            case 7: sx = w - 1 - y; sy = h - 1 - x; break;
            default: sx = w - 1 - y; sy = x; break;
            }
            memcpy(pixels + ((size_t)y * (size_t)ow + (size_t)x) * 4,
                   image->pixels + ((size_t)sy * (size_t)w + (size_t)sx) * 4, 4);
        }
    }
    free(image->pixels);
    image->pixels = pixels;
    image->width = ow;
    image->height = oh;
    return true;
}

/* A cached thumbnail, if it's there and still matches the file (its URI and
   modification time). */
static bool read_cached(const char *cache, const char *uri, time_t mtime, struct rgba *out)
{
    FILE *file = fopen(cache, "rbe");
    if (!file)
        return false;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    png_bytep *rows = NULL;
    out->pixels = NULL;
    bool ok = false;
    if (!info || setjmp(png_jmpbuf(png)))
        goto done;
    png_init_io(png, file);
    png_read_info(png, info);
    /* The keys come before the image in practice; check them before
       decoding it. */
    png_textp text;
    int count = 0;
    png_get_text(png, info, &text, &count);
    bool uri_ok = false, mtime_ok = false;
    for (int i = 0; i < count; ++i) {
        if (strcmp(text[i].key, "Thumb::URI") == 0)
            uri_ok = strcmp(text[i].text, uri) == 0;
        else if (strcmp(text[i].key, "Thumb::MTime") == 0)
            mtime_ok = strtoll(text[i].text, NULL, 10) == (long long)mtime;
    }
    if (!uri_ok || !mtime_ok)
        goto done;
    png_uint_32 width = png_get_image_width(png, info), height = png_get_image_height(png, info);
    if (!width || !height || width > 4096 || height > 4096)
        goto done;
    png_set_expand(png);
    png_set_strip_16(png);
    png_set_gray_to_rgb(png);
    png_set_add_alpha(png, 0xff, PNG_FILLER_AFTER);
    png_set_interlace_handling(png);
    png_read_update_info(png, info);
    out->width = (int)width;
    out->height = (int)height;
    out->pixels = malloc((size_t)width * height * 4);
    rows = malloc(height * sizeof *rows);
    if (!out->pixels || !rows)
        goto done;
    for (png_uint_32 y = 0; y < height; ++y)
        rows[y] = out->pixels + (size_t)y * width * 4;
    png_read_image(png, rows);
    /* Premultiply. */
    for (size_t i = 0; i < (size_t)width * height; ++i) {
        unsigned char *p = out->pixels + i * 4;
        for (int c = 0; c < 3; ++c)
            p[c] = (unsigned char)((p[c] * p[3] + 127) / 255);
    }
    ok = true;
done:
    if (!ok) {
        free(out->pixels);
        out->pixels = NULL;
    }
    free(rows);
    png_destroy_read_struct(png ? &png : NULL, info ? &info : NULL, NULL);
    fclose(file);
    return ok;
}

/* Save a thumbnail to the cache: written to a temporary file beside it,
   then renamed, so no one reads half of one. */
static void write_cached(const char *cache, const char *uri, time_t mtime, off_t size, const struct rgba *image,
                         int source_width, int source_height)
{
    char *temporary = NULL;
    if (asprintf(&temporary, "%s.files-%ld", cache, (long)getpid()) < 0)
        return;
    int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *file = fd >= 0 ? fdopen(fd, "wb") : NULL;
    if (!file) {
        if (fd >= 0)
            close(fd);
        free(temporary);
        return;
    }
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    unsigned char *straight = malloc((size_t)image->width * (size_t)image->height * 4);
    png_bytep *rows = malloc((size_t)image->height * sizeof *rows);
    bool ok = false;
    if (!info || !straight || !rows || setjmp(png_jmpbuf(png)))
        goto done;
    /* PNG holds straight alpha. */
    for (size_t i = 0; i < (size_t)image->width * (size_t)image->height; ++i) {
        const unsigned char *p = image->pixels + i * 4;
        unsigned char *o = straight + i * 4;
        for (int c = 0; c < 3; ++c)
            o[c] = p[3] ? (unsigned char)((p[c] * 255 + p[3] / 2) / p[3]) : 0;
        o[3] = p[3];
    }
    for (int y = 0; y < image->height; ++y)
        rows[y] = straight + (size_t)y * (size_t)image->width * 4;
    char mtime_text[32], size_text[32], width_text[16], height_text[16];
    snprintf(mtime_text, sizeof mtime_text, "%lld", (long long)mtime);
    snprintf(size_text, sizeof size_text, "%lld", (long long)size);
    snprintf(width_text, sizeof width_text, "%d", source_width);
    snprintf(height_text, sizeof height_text, "%d", source_height);
    png_text text[] = {
        {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::URI", .text = (char *)uri},
        {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::MTime", .text = mtime_text},
        {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::Size", .text = size_text},
        {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::Image::Width", .text = width_text},
        {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Thumb::Image::Height", .text = height_text},
        {.compression = PNG_TEXT_COMPRESSION_NONE, .key = "Software", .text = "callia"},
    };
    png_init_io(png, file);
    png_set_IHDR(png, info, (png_uint_32)image->width, (png_uint_32)image->height, 8, PNG_COLOR_TYPE_RGBA,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_set_text(png, info, text, (int)(sizeof text / sizeof *text));
    png_write_info(png, info);
    png_write_image(png, rows);
    png_write_end(png, NULL);
    ok = true;
done:
    png_destroy_write_struct(png ? &png : NULL, info ? &info : NULL);
    free(rows);
    free(straight);
    if (fclose(file) != 0)
        ok = false;
    if (!ok || rename(temporary, cache) != 0)
        unlink(temporary);
    free(temporary);
}

/* mkdir -p, private: the cache shows what you've looked at. */
void fs_make_private_directories(char *path)
{
    for (char *at = path + 1; *at; ++at) {
        if (*at == '/') {
            *at = 0;
            mkdir(path, 0700);
            *at = '/';
        }
    }
    mkdir(path, 0700);
}

/* Make a thumbnail of path for a box of size: from the cache when it's
   there and current, else from the image, saving it to the cache. */
static bool make_thumbnail(const char *thumbs_dir, const char *path, time_t mtime, off_t file_size, int size,
                           struct rgba *out)
{
    size_t class = 0;
    while (class + 1 < sizeof thumb_classes / sizeof *thumb_classes && thumb_classes[class].size < size)
        ++class;
    char *uri = fs_path_uri(path), *cache = NULL;
    char hash[33];
    if (!uri)
        return false;
    md5_hex(uri, hash);
    /* Never thumbnails of thumbnails, as the spec asks. */
    size_t dir_length = thumbs_dir ? strlen(thumbs_dir) : 0;
    bool cacheable = thumbs_dir && hash[0] && !(strncmp(path, thumbs_dir, dir_length) == 0 && path[dir_length] == '/');
    if (cacheable && asprintf(&cache, "%s/%s/%s.png", thumbs_dir, thumb_classes[class].name, hash) < 0)
        cache = NULL;

    struct rgba stored = {0};
    bool ok = cache && read_cached(cache, uri, mtime, &stored);
    if (!ok) {
        FILE *file = fopen(path, "rbe");
        DeskImage image;
        char error[128];
        if (file && desk_image_load(file, &image, thumb_max_bytes, DESK_IMAGE_SHRINK, error, sizeof error)) {
            struct rgba full = {(int)image.width, (int)image.height, image.pixels};
            ok = rgba_fit(&full, thumb_classes[class].size, &stored) && rgba_orient(&stored, image.orientation);
            bool turned = image.orientation >= 5 && image.orientation <= 8;
            free(image.pixels);
            if (ok && cache) {
                char *directory = strdup(cache);
                char *slash = directory ? strrchr(directory, '/') : NULL;
                if (slash) {
                    *slash = 0;
                    fs_make_private_directories(directory);
                }
                free(directory);
                write_cached(cache, uri, mtime, file_size, &stored, turned ? (int)image.height : (int)image.width,
                             turned ? (int)image.width : (int)image.height);
            }
        }
        if (file)
            fclose(file);
    }
    free(uri);
    free(cache);
    if (!ok) {
        free(stored.pixels);
        return false;
    }
    ok = rgba_fit(&stored, size, out);
    free(stored.pixels);
    return ok;
}


/* Folder sizes, from files.c's sizer: apparent sizes of regular files,
   without following links or leaving the filesystem. A count that has run
   SIZE_YIELD seconds while newer ones wait stops and goes behind them. */

static double monotonic(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + now.tv_nsec / 1e9;
}

/* Sum what's under the open directory fd (taken over), on this device.
   False when it gave way. */
static bool sum_tree(struct job *job, int fd, dev_t device, double started)
{
    DIR *directory = fdopendir(fd);
    if (!directory) {
        close(fd);
        return true;
    }
    struct dirent *item;
    unsigned seen = 0;
    bool going = true;
    while (going && (item = readdir(directory))) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0)
            continue;
        if (++seen % 512 == 0 && (fs.stopping || (atomic_load(&fs.size_waiting) > 0 && monotonic() - started > SIZE_YIELD))) {
            going = false;
            break;
        }
        struct stat info;
        if (fstatat(dirfd(directory), item->d_name, &info, AT_SYMLINK_NOFOLLOW) != 0)
            continue;
        if (S_ISDIR(info.st_mode)) {
            job->folders++;
            if (info.st_dev != device)
                continue;
            int child = openat(dirfd(directory), item->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (child >= 0)
                going = sum_tree(job, child, device, started);
        } else {
            job->files++;
            if (S_ISREG(info.st_mode))
                job->bytes += info.st_size;
        }
    }
    closedir(directory);
    return going;
}

static void count_size(struct job *job)
{
    job->bytes = job->files = job->folders = 0;
    int fd = open(job->path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    struct stat info;
    if (fd < 0 || fstat(fd, &info) != 0) {
        if (fd >= 0)
            close(fd);
        job->complete = true; /* Unreadable: nothing in it counts. */
        return;
    }
    job->complete = sum_tree(job, fd, info.st_dev, monotonic());
}

/* The workers */

static void post_done(struct job *job)
{
    job->next = fs.done;
    fs.done = job;
    uint64_t one = 1;
    if (write(fs.done_fd, &one, sizeof one) < 0) {
        /* The counter is full: the loop is waking already. */
    }
}

static void block_signals(void)
{
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);
}

/* Folders first, then thumbnails, the newest asked first: what's on screen. */
static void *lister(void *unused)
{
    (void)unused;
    block_signals();
    pthread_mutex_lock(&fs.lock);
    for (;;) {
        while (!fs.lists && !fs.thumb_jobs && !fs.stopping)
            pthread_cond_wait(&fs.wake, &fs.lock);
        if (fs.stopping)
            break;
        struct job **queue = fs.lists ? &fs.lists : &fs.thumb_jobs;
        struct job *job = *queue;
        *queue = job->next;
        pthread_mutex_unlock(&fs.lock);
        if (job->kind == JOB_LIST)
            listing_read(&job->listing, job->path);
        else
            job->ok = make_thumbnail(fs.thumbs_dir, job->path, (time_t)job->mtime, (off_t)job->file_size, job->size,
                                     &job->image);
        pthread_mutex_lock(&fs.lock);
        post_done(job);
    }
    pthread_mutex_unlock(&fs.lock);
    return NULL;
}

static void *sizer(void *unused)
{
    (void)unused;
    block_signals();
    pthread_mutex_lock(&fs.lock);
    for (;;) {
        while (!fs.size_jobs && !fs.stopping)
            pthread_cond_wait(&fs.wake_sizer, &fs.lock);
        if (fs.stopping)
            break;
        struct job *job = fs.size_jobs;
        fs.size_jobs = job->next;
        atomic_fetch_sub(&fs.size_waiting, 1);
        pthread_mutex_unlock(&fs.lock);
        count_size(job);
        pthread_mutex_lock(&fs.lock);
        if (!job->complete && !fs.stopping) {
            /* Behind the others, from the start. */
            struct job **last = &fs.size_jobs;
            while (*last)
                last = &(*last)->next;
            job->next = NULL;
            *last = job;
            atomic_fetch_add(&fs.size_waiting, 1);
            continue;
        }
        post_done(job);
    }
    pthread_mutex_unlock(&fs.lock);
    return NULL;
}

static char *thumbnails_directory(void)
{
    const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    char *path = NULL;
    if (cache && cache[0] == '/') {
        if (asprintf(&path, "%s/thumbnails", cache) < 0)
            path = NULL;
    } else if (home && home[0] && asprintf(&path, "%s/.cache/thumbnails", home) < 0) {
        path = NULL;
    }
    return path;
}

static bool start(void)
{
    if (fs.started)
        return true;
    fs.done_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (fs.done_fd < 0)
        return false;
    fs.inotify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    fs.thumbs_dir = thumbnails_directory();
    for (size_t i = 0; i < KEPT; ++i)
        fs.folders[i].wd = -1;
    if (pthread_create(&fs.lister, NULL, lister, NULL) != 0) {
        close(fs.done_fd);
        fs.done_fd = -1;
        return false;
    }
    if (pthread_create(&fs.sizer, NULL, sizer, NULL) != 0) {
        pthread_mutex_lock(&fs.lock);
        fs.stopping = true;
        pthread_cond_signal(&fs.wake);
        pthread_mutex_unlock(&fs.lock);
        pthread_join(fs.lister, NULL);
        fs.stopping = false;
        close(fs.done_fd);
        fs.done_fd = -1;
        return false;
    }
    fs.started = true;
    return true;
}

static struct job *job_new(enum job_kind kind, const char *path)
{
    struct job *job = calloc(1, sizeof *job);
    if (!job || !(job->path = strdup(path))) {
        free(job);
        return NULL;
    }
    job->kind = kind;
    job->queued_at = now_seconds();
    return job;
}

static void job_free(struct job *job)
{
    listing_free(&job->listing);
    free(job->image.pixels);
    free(job->path);
    free(job);
}

/* On a queue, the newest first. */
static void job_push(struct job **queue, struct job *job, pthread_cond_t *wake)
{
    pthread_mutex_lock(&fs.lock);
    job->next = *queue;
    *queue = job;
    if (queue == &fs.size_jobs)
        atomic_fetch_add(&fs.size_waiting, 1);
    pthread_cond_signal(wake);
    pthread_mutex_unlock(&fs.lock);
}

/* Folders */

static void queue_read(struct folder *folder)
{
    if (fs.synchronous) {
        listing_free(&folder->listing);
        listing_read(&folder->listing, folder->path);
        folder->generation++;
        return;
    }
    if (folder->queued) {
        folder->again = true;
        return;
    }
    struct job *job = job_new(JOB_LIST, folder->path);
    if (!job)
        return;
    folder->queued = true;
    folder->again = false;
    folder->due = 0;
    job_push(&fs.lists, job, &fs.wake);
}

static void folder_drop(struct folder *folder)
{
    if (folder->wd >= 0 && fs.inotify >= 0)
        inotify_rm_watch(fs.inotify, folder->wd);
    free(folder->path);
    listing_free(&folder->listing);
    *folder = (struct folder){.wd = -1};
}

static struct folder *folder_find(const char *path)
{
    for (size_t i = 0; i < KEPT; ++i) {
        if (fs.folders[i].path && strcmp(fs.folders[i].path, path) == 0)
            return &fs.folders[i];
    }
    return NULL;
}

/* The folder at path, asked for: kept, watched and read, in the place of
   the least used one when all are taken. NULL when it can't be. */
static struct folder *folder_get(const char *path)
{
    if (!start())
        return NULL;
    double now = now_seconds();
    struct folder *folder = folder_find(path);
    if (folder) {
        folder->used = now;
        return folder;
    }
    struct folder *oldest = &fs.folders[0];
    for (size_t i = 0; i < KEPT; ++i) {
        if (!fs.folders[i].path) {
            oldest = &fs.folders[i];
            break;
        }
        if (fs.folders[i].used < oldest->used)
            oldest = &fs.folders[i];
    }
    /* One still being read loses its result: it finds no folder. */
    folder_drop(oldest);
    folder = oldest;
    if (!(folder->path = strdup(path)))
        return NULL;
    folder->used = now;
    if (fs.inotify >= 0)
        folder->wd = inotify_add_watch(fs.inotify, path, WATCH_MASK);
    queue_read(folder);
    return folder;
}

/* Thumbnails, kept as images by name, memory:fs/N. */

static int thumb_bucket(int size)
{
    static const int buckets[] = {64, 96, 128, 192, 256, 384, 512};
    for (size_t i = 0; i < sizeof buckets / sizeof *buckets; ++i) {
        if (size <= buckets[i])
            return buckets[i];
    }
    return 512;
}

static void thumb_free(struct thumb *thumb)
{
    if (thumb->ready)
        render_image_drop(thumb->name);
    free(thumb->path);
}

/* Room for one more: the one drawn or asked for longest ago goes, unless
   it's being made. */
static void thumbs_trim(void)
{
    if (fs.thumb_count < THUMBS_KEPT)
        return;
    size_t oldest = SIZE_MAX;
    double oldest_used = 0;
    for (size_t i = 0; i < fs.thumb_count; ++i) {
        const struct thumb *thumb = &fs.thumbs[i];
        if (thumb->queued)
            continue;
        double drawn = thumb->ready ? render_image_drawn(thumb->name) : 0;
        double used = drawn > thumb->used ? drawn : thumb->used;
        if (oldest == SIZE_MAX || used < oldest_used)
            oldest = i, oldest_used = used;
    }
    if (oldest == SIZE_MAX)
        return;
    thumb_free(&fs.thumbs[oldest]);
    fs.thumbs[oldest] = fs.thumbs[--fs.thumb_count];
}

static struct thumb *thumb_find(const char *path, int size)
{
    for (size_t i = 0; i < fs.thumb_count; ++i) {
        if (fs.thumbs[i].size == size && strcmp(fs.thumbs[i].path, path) == 0)
            return &fs.thumbs[i];
    }
    return NULL;
}

/* Sizes */

static struct size_count *size_find(const char *path, bool make)
{
    struct size_count *free_slot = NULL, *oldest = NULL;
    for (size_t i = 0; i < SIZES_KEPT; ++i) {
        struct size_count *s = &fs.sizes[i];
        if (s->path && strcmp(s->path, path) == 0)
            return s;
        if (!s->path && !free_slot)
            free_slot = s;
        if (s->path && !s->queued && (!oldest || s->counted < oldest->counted))
            oldest = s;
    }
    if (!make)
        return NULL;
    struct size_count *slot = free_slot ? free_slot : oldest;
    if (!slot)
        return NULL;
    free(slot->path);
    *slot = (struct size_count){.path = strdup(path)};
    return slot->path ? slot : NULL;
}

/* Mounts: removable drives are mounted in /run/media, /media and /mnt. */

static void mounts_free(void)
{
    for (size_t i = 0; i < fs.mount_count; ++i) {
        free(fs.mounts[i].path);
        free(fs.mounts[i].device);
        free(fs.mounts[i].type);
    }
    fs.mount_count = 0;
}

/* Undo mountinfo's octal escapes (\040 for a space) in place. */
static void unescape_mount(char *text)
{
    char *out = text;
    for (const char *in = text; *in;) {
        if (in[0] == '\\' && in[1] >= '0' && in[1] <= '3' && in[2] >= '0' && in[2] <= '7' && in[3] >= '0' &&
            in[3] <= '7') {
            *out++ = (char)((in[1] - '0') * 64 + (in[2] - '0') * 8 + (in[3] - '0'));
            in += 4;
        } else {
            *out++ = *in++;
        }
    }
    *out = 0;
}

static void mounts_read(void)
{
    mounts_free();
    fs.mounts_read = true;
    FILE *stream = fopen("/proc/self/mountinfo", "re");
    if (!stream)
        return;
    static const char *const roots[] = {"/run/media/", "/media/", "/mnt/"};
    char line[PATH_MAX * 2 + 256];
    while (fs.mount_count < MOUNTS_MAX && fgets(line, sizeof line, stream)) {
        /* ID PARENT MAJ:MIN ROOT POINT OPTIONS [OPTIONAL...] - TYPE SOURCE SUPER */
        char *fields[6], *save = NULL, *field = strtok_r(line, " \n", &save);
        int n = 0;
        while (field && n < 5) {
            fields[n++] = field;
            field = strtok_r(NULL, " \n", &save);
        }
        if (n < 5)
            continue;
        while (field && strcmp(field, "-") != 0)
            field = strtok_r(NULL, " \n", &save);
        char *type = field ? strtok_r(NULL, " \n", &save) : NULL;
        char *source = type ? strtok_r(NULL, " \n", &save) : NULL;
        char *point = fields[4];
        unescape_mount(point);
        bool removable = false;
        for (size_t i = 0; i < sizeof roots / sizeof *roots; ++i)
            removable |= strncmp(point, roots[i], strlen(roots[i])) == 0;
        /* /run/media/$USER itself can be a mount: only what's inside it counts. */
        if (!removable || (strncmp(point, "/run/media/", 11) == 0 && !strchr(point + 11, '/')))
            continue;
        bool seen = false;
        for (size_t i = 0; i < fs.mount_count && !seen; ++i)
            seen = strcmp(fs.mounts[i].path, point) == 0;
        if (seen)
            continue;
        if (source)
            unescape_mount(source);
        struct mount *m = &fs.mounts[fs.mount_count];
        m->path = strdup(point);
        m->device = strdup(source ? source : "");
        m->type = strdup(type ? type : "");
        if (!m->path || !m->device || !m->type) {
            free(m->path);
            free(m->device);
            free(m->type);
            break;
        }
        fs.mount_count++;
    }
    fclose(stream);
}

/* The loop */

void fs_pollfds(struct pollfd *fds)
{
    fds[0] = (struct pollfd){fs.started ? fs.done_fd : -1, POLLIN, 0};
    fds[1] = (struct pollfd){fs.started ? fs.inotify : -1, POLLIN, 0};
    fds[2] = (struct pollfd){fs.mounts_fd, POLLPRI, 0};
    fds[3] = (struct pollfd){transfer_fd(), POLLIN, 0};
}

double fs_deadline(void)
{
    double due = -1;
    for (size_t i = 0; i < KEPT; ++i) {
        if (fs.folders[i].path && fs.folders[i].due > 0 && (due < 0 || fs.folders[i].due < due))
            due = fs.folders[i].due;
    }
    return due;
}

static void finish(struct job *job, bool *changed)
{
    if (job->kind == JOB_LIST) {
        struct folder *folder = folder_find(job->path);
        if (!folder || !folder->queued)
            return;
        folder->queued = false;
        listing_free(&folder->listing);
        folder->listing = job->listing;
        job->listing = (struct listing){0};
        if (!++folder->generation)
            folder->generation = 1;
        /* A folder made again after it went: watch the new one. */
        if (folder->wd < 0 && fs.inotify >= 0 && !folder->listing.error)
            folder->wd = inotify_add_watch(fs.inotify, folder->path, WATCH_MASK);
        if (folder->again)
            queue_read(folder);
        *changed = true;
    } else if (job->kind == JOB_THUMB) {
        struct thumb *thumb = thumb_find(job->path, job->size);
        if (!thumb)
            return;
        thumb->queued = false;
        if (job->ok && thumb->mtime == job->mtime) {
            snprintf(thumb->name, sizeof thumb->name, "memory:fs/%u", ++fs.thumb_serial);
            thumb->ready = render_image_put(thumb->name, job->image.pixels, job->image.width, job->image.height);
            thumb->failed = !thumb->ready;
        } else if (thumb->mtime == job->mtime) {
            thumb->failed = true;
        }
        *changed = true;
    } else {
        struct size_count *size = size_find(job->path, false);
        if (!size)
            return;
        size->queued = false;
        size->known = true;
        size->bytes = job->bytes;
        size->files = job->files;
        size->folders = job->folders;
        size->counted = now_seconds();
        *changed = true;
    }
}

void fs_dispatch(const struct pollfd *fds, double now)
{
    bool changed = false;
    if (fds[3].revents & POLLIN)
        transfer_dispatch();
    if (fds[2].revents & (POLLPRI | POLLERR)) {
        mounts_read();
        changed = true;
    }
    if (!fs.started) {
        if (changed)
            services_changed(WATCH_FILES);
        return;
    }
    if (fds[1].revents & POLLIN) {
        char buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
        ssize_t length;
        while ((length = read(fs.inotify, buffer, sizeof buffer)) > 0) {
            for (char *at = buffer; at < buffer + length;) {
                const struct inotify_event *event = (const struct inotify_event *)at;
                at += sizeof *event + event->len;
                for (size_t i = 0; i < KEPT; ++i) {
                    struct folder *folder = &fs.folders[i];
                    if (!folder->path || folder->wd != event->wd)
                        continue;
                    if (event->mask & IN_IGNORED)
                        folder->wd = -1; /* The folder went: the read says so. */
                    if (!folder->due)
                        folder->due = now + SETTLE;
                }
            }
        }
    }
    if (fds[0].revents & POLLIN) {
        uint64_t count;
        if (read(fs.done_fd, &count, sizeof count) < 0) {
            /* Nothing to read. */
        }
        pthread_mutex_lock(&fs.lock);
        struct job *done = fs.done;
        fs.done = NULL;
        pthread_mutex_unlock(&fs.lock);
        while (done) {
            struct job *job = done;
            done = job->next;
            finish(job, &changed);
            job_free(job);
        }
    }
    for (size_t i = 0; i < KEPT; ++i) {
        struct folder *folder = &fs.folders[i];
        if (folder->path && folder->due > 0 && folder->due <= now)
            queue_read(folder);
    }
    if (changed)
        services_changed(WATCH_FILES);
}

void fs_stop(void)
{
    transfer_stop();
    if (fs.started) {
        pthread_mutex_lock(&fs.lock);
        fs.stopping = true;
        pthread_cond_signal(&fs.wake);
        pthread_cond_signal(&fs.wake_sizer);
        pthread_mutex_unlock(&fs.lock);
        pthread_join(fs.lister, NULL);
        pthread_join(fs.sizer, NULL);
        for (struct job **lists[] = {&fs.lists, &fs.thumb_jobs, &fs.size_jobs, &fs.done}, ***list = lists;
             list < lists + 4; ++list) {
            while (**list) {
                struct job *job = **list;
                **list = job->next;
                job_free(job);
            }
        }
        if (fs.inotify >= 0)
            close(fs.inotify);
        close(fs.done_fd);
        fs.inotify = fs.done_fd = -1;
        atomic_store(&fs.size_waiting, 0);
    }
    for (size_t i = 0; i < KEPT; ++i)
        folder_drop(&fs.folders[i]);
    for (size_t i = 0; i < fs.thumb_count; ++i)
        thumb_free(&fs.thumbs[i]);
    free(fs.thumbs);
    fs.thumbs = NULL;
    fs.thumb_count = 0;
    for (size_t i = 0; i < SIZES_KEPT; ++i) {
        free(fs.sizes[i].path);
        fs.sizes[i] = (struct size_count){0};
    }
    mounts_free();
    fs.mounts_read = false;
    if (fs.mounts_fd >= 0)
        close(fs.mounts_fd);
    fs.mounts_fd = -1;
    free(fs.thumbs_dir);
    fs.thumbs_dir = NULL;
    if (fs.apps_loaded)
        desk_apps_free(&fs.apps);
    fs.apps_loaded = false;
    fs.started = fs.stopping = false;
}

/* Paths */

/* path with ~ expanded, . and .. resolved by name and slashes single, into
   out; false when it doesn't fit or isn't absolute. */
bool fs_normalize(const char *path, char *out, size_t size)
{
    char joined[PATH_MAX];
    const char *home = getenv("HOME");
    if (path[0] == '~' && (path[1] == '/' || !path[1]) && home && home[0]) {
        if ((size_t)snprintf(joined, sizeof joined, "%s%s", home, path + 1) >= sizeof joined)
            return false;
    } else if ((size_t)snprintf(joined, sizeof joined, "%s", path) >= sizeof joined) {
        return false;
    }
    if (joined[0] != '/' || size < 2)
        return false;
    size_t length = 0;
    out[length++] = '/';
    for (const char *at = joined; *at;) {
        while (*at == '/')
            ++at;
        const char *end = at;
        while (*end && *end != '/')
            ++end;
        size_t part = (size_t)(end - at);
        if (part == 0 || (part == 1 && at[0] == '.')) {
            /* Nothing. */
        } else if (part == 2 && at[0] == '.' && at[1] == '.') {
            while (length > 1 && out[length - 1] != '/')
                --length;
            if (length > 1)
                --length;
        } else {
            if (length > 1)
                out[length++] = '/';
            if (length + part + 1 > size)
                return false;
            memcpy(out + length, at, part);
            length += part;
        }
        at = end;
    }
    out[length] = '\0';
    return true;
}

const char *fs_check_path(lua_State *L, int index, char *out, size_t size)
{
    const char *path = luaL_checkstring(L, index);
    if (!fs_normalize(path, out, size))
        luaL_argerror(L, index, "not an absolute path");
    return out;
}

/* Lua */

static int lua_generation(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    script_reads(L, WATCH_FILES);
    struct folder *folder = folder_get(path);
    if (!folder || !folder->generation)
        return 0;
    lua_pushinteger(L, folder->generation);
    return 1;
}

void fs_set_string(lua_State *L, const char *key, const char *value)
{
    lua_pushstring(L, value);
    lua_setfield(L, -2, key);
}

void fs_set_integer(lua_State *L, const char *key, long long value)
{
    lua_pushinteger(L, value);
    lua_setfield(L, -2, key);
}

void fs_set_boolean(lua_State *L, const char *key, bool value)
{
    if (!value)
        return; /* Left out: nil is false, and the tables stay small. */
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, key);
}

static int lua_list(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    script_reads(L, WATCH_FILES);
    struct folder *folder = folder_get(path);
    if (!folder || !folder->generation)
        return 0;
    const struct listing *listing = &folder->listing;
    lua_createtable(L, 0, 4);
    fs_set_string(L, "path", folder->path);
    if (listing->error)
        fs_set_string(L, "error", strerror(listing->error));
    fs_set_integer(L, "generation", folder->generation);
    lua_createtable(L, (int)listing->count, 0);
    for (size_t i = 0; i < listing->count; ++i) {
        const struct entry *e = &listing->entries[i];
        lua_createtable(L, 0, 6);
        fs_set_string(L, "name", e->name);
        fs_set_integer(L, "size", e->size);
        lua_pushnumber(L, e->mtime);
        lua_setfield(L, -2, "mtime");
        fs_set_integer(L, "mode", e->mode);
        fs_set_boolean(L, "dir", e->dir);
        fs_set_boolean(L, "link", e->link);
        fs_set_boolean(L, "broken", e->broken);
        fs_set_boolean(L, "hidden", e->hidden);
        fs_set_boolean(L, "exec", e->exec);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    lua_setfield(L, -2, "entries");
    return 1;
}

/* thumbnail(path, size, mtime): mtime is the file's (from the listing), so
   a changed image gets a new one. */
static int lua_thumbnail(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    int size = thumb_bucket((int)luaL_checkinteger(L, 2));
    long long mtime = (long long)luaL_optnumber(L, 3, 0);
    script_reads(L, WATCH_FILES);
    struct thumb *thumb = thumb_find(path, size);
    if (thumb && thumb->mtime != mtime && !thumb->queued) {
        /* Changed since: made again. */
        if (thumb->ready)
            render_image_drop(thumb->name);
        thumb->ready = thumb->failed = false;
        thumb->mtime = mtime;
    }
    if (!thumb) {
        if (!start())
            return 0;
        thumbs_trim();
        struct thumb *grown = realloc(fs.thumbs, (fs.thumb_count + 1) * sizeof *grown);
        char *copy = strdup(path);
        if (!grown || !copy) {
            free(copy);
            if (grown)
                fs.thumbs = grown;
            return 0;
        }
        fs.thumbs = grown;
        thumb = &fs.thumbs[fs.thumb_count++];
        *thumb = (struct thumb){.path = copy, .size = size, .mtime = mtime};
    }
    thumb->used = now_seconds();
    if (thumb->ready) {
        lua_pushstring(L, thumb->name);
        return 1;
    }
    if (thumb->failed) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (!thumb->queued) {
        struct stat info;
        if (stat(path, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size == 0) {
            thumb->failed = true;
            lua_pushboolean(L, 0);
            return 1;
        }
        struct job *job = job_new(JOB_THUMB, path);
        if (!job)
            return 0;
        job->size = size;
        job->mtime = mtime;
        job->file_size = info.st_size;
        if (fs.synchronous) {
            bool changed = false;
            thumb->queued = true;
            job->ok = make_thumbnail(fs.thumbs_dir, path, (time_t)mtime, (off_t)info.st_size, size, &job->image);
            finish(job, &changed);
            job_free(job);
            if (thumb->ready) {
                lua_pushstring(L, thumb->name);
                return 1;
            }
            lua_pushboolean(L, 0);
            return 1;
        }
        thumb->queued = true;
        job_push(&fs.thumb_jobs, job, &fs.wake);
    }
    return 0;
}

static int lua_size(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    script_reads(L, WATCH_FILES);
    if (!start())
        return 0;
    struct size_count *size = size_find(path, true);
    if (!size)
        return 0;
    double now = now_seconds();
    if (!size->queued && (!size->known || now - size->counted > SIZE_STALE)) {
        struct job *job = job_new(JOB_SIZE, path);
        if (job) {
            size->queued = true;
            if (fs.synchronous) {
                bool changed = false;
                count_size(job);
                finish(job, &changed);
                job_free(job);
            } else {
                job_push(&fs.size_jobs, job, &fs.wake_sizer);
            }
        }
    }
    if (!size->known)
        return 0;
    lua_createtable(L, 0, 3);
    fs_set_integer(L, "bytes", size->bytes);
    fs_set_integer(L, "files", size->files);
    fs_set_integer(L, "folders", size->folders);
    return 1;
}

static int lua_mounts(lua_State *L)
{
    script_reads(L, WATCH_FILES);
    if (fs.mounts_fd < 0 && !fs.synchronous)
        fs.mounts_fd = open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
    if (!fs.mounts_read)
        mounts_read();
    lua_createtable(L, (int)fs.mount_count, 0);
    for (size_t i = 0; i < fs.mount_count; ++i) {
        const struct mount *m = &fs.mounts[i];
        lua_createtable(L, 0, 4);
        fs_set_string(L, "path", m->path);
        const char *slash = strrchr(m->path, '/');
        fs_set_string(L, "name", slash && slash[1] ? slash + 1 : m->path);
        fs_set_string(L, "device", m->device);
        fs_set_string(L, "type", m->type);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

static int lua_usage(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    struct statvfs info;
    if (statvfs(path, &info) != 0)
        return 0;
    lua_createtable(L, 0, 2);
    fs_set_integer(L, "total", (long long)info.f_blocks * (long long)info.f_frsize);
    fs_set_integer(L, "free", (long long)info.f_bavail * (long long)info.f_frsize);
    return 1;
}

static int lua_stat(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    struct stat info, target;
    if (lstat(path, &info) != 0) {
        lua_pushnil(L);
        lua_pushstring(L, strerror(errno));
        return 2;
    }
    bool link = S_ISLNK(info.st_mode);
    bool broken = link && stat(path, &target) != 0;
    const struct stat *shown = link && !broken ? &target : &info;
    lua_createtable(L, 0, 12);
    fs_set_boolean(L, "dir", S_ISDIR(shown->st_mode));
    fs_set_boolean(L, "link", link);
    fs_set_boolean(L, "broken", broken);
    fs_set_boolean(L, "exec", S_ISREG(shown->st_mode) && (shown->st_mode & 0111));
    if (link) {
        char to[PATH_MAX];
        ssize_t length = readlink(path, to, sizeof to - 1);
        if (length >= 0) {
            to[length] = 0;
            fs_set_string(L, "target", to);
        }
    }
    fs_set_integer(L, "size", shown->st_size);
    fs_set_integer(L, "mode", shown->st_mode);
    lua_pushnumber(L, (double)shown->st_mtim.tv_sec + shown->st_mtim.tv_nsec / 1e9);
    lua_setfield(L, -2, "mtime");
    lua_pushnumber(L, (double)shown->st_atim.tv_sec + shown->st_atim.tv_nsec / 1e9);
    lua_setfield(L, -2, "atime");
    lua_pushnumber(L, (double)shown->st_ctim.tv_sec + shown->st_ctim.tv_nsec / 1e9);
    lua_setfield(L, -2, "ctime");
    struct passwd *user = getpwuid(shown->st_uid);
    struct group *group = getgrgid(shown->st_gid);
    if (user)
        fs_set_string(L, "owner", user->pw_name);
    else
        fs_set_integer(L, "owner", shown->st_uid);
    if (group)
        fs_set_string(L, "group", group->gr_name);
    else
        fs_set_integer(L, "group", shown->st_gid);
    return 1;
}

/* make(folder, name, "folder" | "file"): never over something there; a
   taken name gets " 2", " 3" before its extension (a file's). */
static int lua_make(lua_State *L)
{
    char parent[PATH_MAX];
    fs_check_path(L, 1, parent, sizeof parent);
    const char *name = luaL_checkstring(L, 2);
    static const char *const kinds[] = {"folder", "file", NULL};
    bool folder = luaL_checkoption(L, 3, "folder", kinds) == 0;
    script_no_binding(L, "fs.make");
    if (!fs_may_modify(parent)) {
        lua_pushnil(L);
        fs_push_protected(L, parent);
        return 2;
    }
    if (!name[0] || strchr(name, '/') || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return luaL_argerror(L, 2, "not a name");
    const char *dot = folder ? NULL : strrchr(name, '.');
    if (dot == name)
        dot = NULL;
    size_t stem = dot ? (size_t)(dot - name) : strlen(name);
    int directory = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0) {
        lua_pushnil(L);
        lua_pushstring(L, strerror(errno));
        return 2;
    }
    char candidate[NAME_MAX + 1];
    int error = EEXIST;
    for (int n = 1; n < 1000 && error == EEXIST; ++n) {
        int length = n == 1 ? snprintf(candidate, sizeof candidate, "%s", name)
                            : snprintf(candidate, sizeof candidate, "%.*s %d%s", (int)stem, name, n, dot ? dot : "");
        if (length < 0 || (size_t)length >= sizeof candidate) {
            error = ENAMETOOLONG;
            break;
        }
        if (folder) {
            error = mkdirat(directory, candidate, 0777) == 0 ? 0 : errno;
        } else {
            int fd = openat(directory, candidate, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
            error = fd >= 0 ? 0 : errno;
            if (fd >= 0)
                close(fd);
        }
    }
    close(directory);
    if (error) {
        lua_pushnil(L);
        lua_pushstring(L, strerror(error));
        return 2;
    }
    lua_pushstring(L, candidate);
    return 1;
}

static int lua_less(lua_State *L)
{
    lua_pushboolean(L, natural_compare(luaL_checkstring(L, 1), luaL_checkstring(L, 2)) < 0);
    return 1;
}

static bool load_apps(void)
{
    if (!fs.apps_loaded && desk_apps_load(&fs.apps) == 0)
        fs.apps_loaded = true;
    return fs.apps_loaded;
}

static const char *mime_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    return desk_mime_type(load_apps() ? &fs.apps : NULL, path, slash ? slash + 1 : path);
}

static int lua_mime(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    lua_pushstring(L, mime_of(path));
    return 1;
}

static int lua_apps(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    const char *mime = mime_of(path);
    const DeskApp *found[32];
    size_t count = fs.apps_loaded ? desk_apps_for(&fs.apps, mime, found, 32) : 0;
    if (count > 32)
        count = 32;
    lua_createtable(L, (int)count, 0);
    for (size_t i = 0; i < count; ++i) {
        lua_createtable(L, 0, 2);
        fs_set_string(L, "id", found[i]->id);
        fs_set_string(L, "name", found[i]->name ? found[i]->name : found[i]->id);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

static int lua_open(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    const char *id = luaL_optstring(L, 2, NULL);
    script_no_binding(L, "fs.open");
    const char *mime = mime_of(path);
    const DeskApp *app = NULL;
    if (fs.apps_loaded)
        app = id ? desk_app_find(&fs.apps, id) : (desk_apps_for(&fs.apps, mime, &app, 1), app);
    if (!app) {
        lua_pushnil(L);
        if (id)
            lua_pushfstring(L, "no application %s", id);
        else
            lua_pushfstring(L, "no application opens %s", mime);
        return 2;
    }
    char directory[PATH_MAX];
    snprintf(directory, sizeof directory, "%s", path);
    char *slash = strrchr(directory, '/');
    if (slash)
        slash[slash == directory] = '\0';
    char *paths[] = {path};
    const char *terminal = getenv("CALLIA_TERMINAL");
    int error = desk_app_launch(app, paths, 1, terminal && terminal[0] ? terminal : "deal -e", directory);
    if (error) {
        lua_pushnil(L);
        lua_pushfstring(L, "%s: %s", app->name ? app->name : app->id, strerror(error));
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

/* all_apps(): every application a person would choose from, by name. */
static int compare_app_names(const void *a, const void *b)
{
    const DeskApp *x = *(const DeskApp *const *)a, *y = *(const DeskApp *const *)b;
    return strcasecmp(x->name ? x->name : x->id, y->name ? y->name : y->id);
}

static int lua_all_apps(lua_State *L)
{
    size_t count = 0;
    const DeskApp **list = NULL;
    if (load_apps() && fs.apps.app_count) {
        list = malloc(sizeof *list * fs.apps.app_count);
        if (!list)
            return luaL_error(L, "out of memory");
        for (size_t i = 0; i < fs.apps.app_count; ++i)
            if (!fs.apps.apps[i].no_display && fs.apps.apps[i].exec)
                list[count++] = &fs.apps.apps[i];
        qsort(list, count, sizeof *list, compare_app_names);
    }
    lua_createtable(L, (int)count, 0);
    for (size_t i = 0; i < count; ++i) {
        lua_createtable(L, 0, 2);
        fs_set_string(L, "id", list[i]->id);
        fs_set_string(L, "name", list[i]->name ? list[i]->name : list[i]->id);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    free(list);
    return 1;
}

/* set_default(path, id): id opens files of path's type from now on
   (mimeapps.list, as other desktops read it); read again after. */
static int lua_set_default(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    const char *id = luaL_checkstring(L, 2);
    script_no_binding(L, "fs.set_default");
    char mime[256];
    snprintf(mime, sizeof mime, "%s", mime_of(path)); /* The database's: copied before it's read again. */
    int error = desk_mimeapps_set_default(mime, id);
    if (error) {
        lua_pushnil(L);
        lua_pushstring(L, strerror(error));
        return 2;
    }
    if (fs.apps_loaded)
        desk_apps_free(&fs.apps);
    fs.apps_loaded = false;
    lua_pushboolean(L, 1);
    return 1;
}

/* run(path): an executable started in its folder, a script (a text file)
   inside the terminal, as the C files' Run. */
static int lua_run(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    script_no_binding(L, "fs.run");
    const char *mime = mime_of(path);
    bool script = strncmp(mime, "text/", 5) == 0 || strstr(mime, "script") != NULL;
    char directory[PATH_MAX];
    snprintf(directory, sizeof directory, "%s", path);
    char *slash = strrchr(directory, '/');
    if (slash)
        slash[slash == directory] = '\0';
    const char *terminal = getenv("CALLIA_TERMINAL");
    char *argv[] = {path, NULL};
    int error = desk_spawn(argv, script ? (terminal && terminal[0] ? terminal : "deal -e") : NULL, directory);
    if (error) {
        lua_pushnil(L);
        lua_pushstring(L, strerror(error));
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int lua_home(lua_State *L)
{
    const char *home = getenv("HOME");
    lua_pushstring(L, home && home[0] == '/' ? home : "/");
    return 1;
}

static int lua_parent(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    char *slash = strrchr(path, '/');
    if (slash)
        slash[slash == path] = '\0';
    lua_pushstring(L, path);
    return 1;
}

static int lua_normal(lua_State *L)
{
    char path[PATH_MAX];
    if (!fs_normalize(luaL_checkstring(L, 1), path, sizeof path))
        return 0;
    lua_pushstring(L, path);
    return 1;
}

static int fs_open(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"generation", lua_generation}, {"list", lua_list}, {"thumbnail", lua_thumbnail}, {"size", lua_size},
        {"mounts", lua_mounts}, {"usage", lua_usage}, {"stat", lua_stat}, {"make", lua_make},
        {"apps", lua_apps}, {"all_apps", lua_all_apps}, {"set_default", lua_set_default}, {"run", lua_run},
        {"open", lua_open}, {"less", lua_less}, {"mime", lua_mime},
        {"home", lua_home}, {"parent", lua_parent}, {"normal", lua_normal}, {NULL, NULL},
    };
    luaL_newlib(L, functions);
    transfer_register(L);
    return 1;
}

/* Read folders in place, without the workers: for --snapshot. */
void fs_synchronous(void)
{
    fs.synchronous = true;
}

/* require "fs" in an app's state. */
void fs_preload(lua_State *L)
{
    luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_PRELOAD_TABLE);
    lua_pushcfunction(L, fs_open);
    lua_setfield(L, -2, "fs");
    lua_pop(L, 1);
}
