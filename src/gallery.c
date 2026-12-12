/* The wallpapers picker.conf's [browser] points at, for the picker: found by
   a scan, with thumbnails and a hue made on a worker thread and kept in
   ~/.cache/callia-picker/wallpapers (a JPEG per wallpaper, and the hues in one
   file). The worker also decodes the wallpaper itself, so a change never
   holds the surfaces while a large PNG decodes. */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <jpeglib.h>
#include <lauxlib.h>
#include <lua.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define THUMB_W 1280      /* Thumbnails fit this box, keeping their shape. */
#define THUMB_H 800
#define SOFT_W 48         /* The blurred backdrop's width before the GPU stretches it. */
#define RESIDENT 40       /* Thumbnails kept as images; the least used go first. */
#define TILE_W 480        /* Tiles, for the picker's wall: small enough that a screenful */
#define TILE_H 300        /* and its neighbours stay in memory. */
#define RESIDENT_TILES 200
#define RESIDENT_LAYERS 8 /* Wallpapers kept in two layers, two images each. */
#define MASK_W 1280       /* The subject's cut-out, as wide as a thumbnail; the depth half of it. */
#define ENTRIES_MAX 20000
#define DEPTH_MAX 12
#define FULL_BYTES (256u << 20)

enum job_kind { JOB_THUMB, JOB_INDEX, JOB_FULL, JOB_TILE, JOB_LAYERS };

struct job {
    struct job *next;
    enum job_kind kind;
    char *path;
    uint64_t key;
    bool outside; /* The entry's: nothing of it is kept in the cache. */
    /* Results */
    unsigned char *pixels, *soft, *map, *front;
    float top; /* Layers: where the front one starts, as a fraction of the height. */
    int width, height, soft_w, soft_h, map_w, map_h;
    int hue; /* HUE_* or degrees. */
    int size_w, size_h; /* Its shape: the thumbnail's size, which keeps it. */
    char error[160];
};

enum { HUE_UNKNOWN = -1, HUE_NEUTRAL = -2 };

struct entry {
    char *path;
    const char *name; /* In path; or its own, title. */
    char *title;      /* A Workshop video's. */
    uint64_t key;
    int hue;
    int w, h; /* Its shape (the thumbnail's size), 0 until known. */
    bool outside; /* Not in the folders: asked for by its path (a search result's preview). Not listed. */
    bool queued, ready;
    double used;
    bool tile_queued, tile_ready; /* The tile, as the thumbnail. */
    double tile_used;
    bool layers_queued, layers_ready; /* In two layers, once its maps are there. */
    double layers_used, layers_asked;
    float top;
};

static struct {
    struct entry *entries;
    size_t count;
    uint64_t listed; /* Another number each time what gallery_list gives is another. */
    bool learned;    /* A hue or a shape came since: listed goes up with the next list. */
    double listed_at;
    bool scanned;
    char *cache_dir;
    /* key -> hue, from the hues file, sorted by key. */
    struct hue_record { uint64_t key; int hue, w, h; } *hues;
    size_t hue_count, hue_capacity;
    /* The worker */
    pthread_t thread;
    bool started;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    struct job *urgent, *thumbs, *index; /* Queues, in that order. */
    struct job *done;
    bool quit;
    int pipe[2];
    unsigned full_serial;
    void (*full_ready)(const char *path, const char *image, const char *map, const char *soft, const char *error);
} g = {.lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER, .pipe = {-1, -1}};

/* Paths and keys */

static uint64_t fnv(uint64_t hash, const void *data, size_t size)
{
    const unsigned char *byte = data;
    for (size_t i = 0; i < size; ++i)
        hash = (hash ^ byte[i]) * UINT64_C(1099511628211);
    return hash;
}

/* The path, its size and its time: a changed file gets a new thumbnail. */
static uint64_t file_key(const char *path, const struct stat *st)
{
    uint64_t hash = fnv(UINT64_C(14695981039346656037), path, strlen(path));
    int64_t size = st->st_size, time = st->st_mtim.tv_sec, nano = st->st_mtim.tv_nsec;
    hash = fnv(hash, &size, sizeof size);
    hash = fnv(hash, &time, sizeof time);
    return fnv(hash, &nano, sizeof nano);
}

static char *cache_dir(void)
{
    const char *base = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    char *path = NULL;
    if (base && base[0] == '/') {
        if (asprintf(&path, "%s/callia-picker/wallpapers", base) < 0)
            path = NULL;
    } else if (home && home[0]) {
        if (asprintf(&path, "%s/.cache/callia-picker/wallpapers", home) < 0)
            path = NULL;
    }
    return path;
}

static void thumb_path(char *out, size_t size, uint64_t key)
{
    snprintf(out, size, "%s/%016llx.jpg", g.cache_dir ? g.cache_dir : "/nonexistent", (unsigned long long)key);
}

static void tile_path(char *out, size_t size, uint64_t key)
{
    snprintf(out, size, "%s/%016llx-tile.jpg", g.cache_dir ? g.cache_dir : "/nonexistent", (unsigned long long)key);
}

/* What detect.c found, as grey JPEGs: the subject's cover, and how near. */
static void mask_path(char *out, size_t size, uint64_t key)
{
    snprintf(out, size, "%s/%016llx.mask.jpg", g.cache_dir ? g.cache_dir : "/nonexistent", (unsigned long long)key);
}

static void depth_path(char *out, size_t size, uint64_t key)
{
    snprintf(out, size, "%s/%016llx.depth.jpg", g.cache_dir ? g.cache_dir : "/nonexistent", (unsigned long long)key);
}

/* Both there, or all there will be: without the memory for subjects, the depth. */
static bool detected(uint64_t key)
{
    char path[PATH_MAX];
    depth_path(path, sizeof path, key);
    if (access(path, F_OK) != 0)
        return false;
    mask_path(path, sizeof path, key);
    return access(path, F_OK) == 0 || !detect_subjects_fit();
}

/* The hues file: "<key> <hue> <w> <h>" lines, hue in degrees or -2 for
   neutral, w and h the thumbnail's size (its shape). An older line without
   the size is read too; its wallpaper is indexed again for it, and the new
   line, later in the file, wins. */

static int hue_compare(const void *a, const void *b)
{
    uint64_t x = ((const struct hue_record *)a)->key, y = ((const struct hue_record *)b)->key;
    return x < y ? -1 : x > y;
}

static void hues_add(uint64_t key, int hue, int w, int h)
{
    if (g.hue_count == g.hue_capacity) {
        size_t capacity = g.hue_capacity ? g.hue_capacity * 2 : 256;
        struct hue_record *grown = realloc(g.hues, capacity * sizeof *grown);
        if (!grown)
            return;
        g.hues = grown;
        g.hue_capacity = capacity;
    }
    g.hues[g.hue_count++] = (struct hue_record){key, hue, w, h};
}

static void hues_load(void)
{
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/hues", g.cache_dir);
    FILE *file = fopen(path, "r");
    char line[128];
    while (file && fgets(line, sizeof line, file)) {
        unsigned long long key;
        int hue, w = 0, h = 0;
        int got = sscanf(line, "%llx %d %d %d", &key, &hue, &w, &h);
        if (got < 2 || !(hue == HUE_NEUTRAL || (hue >= 0 && hue < 360)))
            continue;
        if (got < 4 || w <= 0 || h <= 0 || w > 65535 || h > 65535)
            w = h = 0;
        hues_add(key, hue, w, h);
    }
    if (file)
        fclose(file);
    if (!g.hue_count) /* None yet (a new cache): g.hues is NULL, which qsort mustn't get. */
        return;
    qsort(g.hues, g.hue_count, sizeof *g.hues, hue_compare);
    /* A key twice (a line from before sizes, then one with): one record, with the size. */
    size_t kept = 0;
    for (size_t i = 0; i < g.hue_count; ++i) {
        if (kept && g.hues[kept - 1].key == g.hues[i].key) {
            if (!g.hues[kept - 1].w)
                g.hues[kept - 1] = g.hues[i];
            continue;
        }
        g.hues[kept++] = g.hues[i];
    }
    g.hue_count = kept;
}

static const struct hue_record *hue_find(uint64_t key)
{
    struct hue_record probe = {key, 0, 0, 0};
    return g.hue_count ? bsearch(&probe, g.hues, g.hue_count, sizeof *g.hues, hue_compare) : NULL;
}

static void hues_append(uint64_t key, int hue, int w, int h)
{
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/hues", g.cache_dir);
    FILE *file = fopen(path, "a");
    if (file) {
        fprintf(file, "%016llx %d %d %d\n", (unsigned long long)key, hue, w, h);
        fclose(file);
    }
}

/* The scan */

static bool wanted_file(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0 ||
                   video_is(name)); /* A video by its poster frame. */
}

static void add_entry(const char *path, const struct stat *st, size_t *capacity)
{
    if (g.count >= ENTRIES_MAX)
        return;
    if (g.count == *capacity) {
        size_t grown_size = *capacity ? *capacity * 2 : 128;
        struct entry *grown = realloc(g.entries, grown_size * sizeof *grown);
        if (!grown)
            return;
        g.entries = grown;
        *capacity = grown_size;
    }
    char *copy = strdup(path);
    if (!copy)
        return;
    uint64_t key = file_key(path, st);
    const struct hue_record *known = hue_find(key);
    g.entries[g.count++] = (struct entry){
        .path = copy, .name = strrchr(copy, '/') + 1, .key = key, .hue = known ? known->hue : HUE_UNKNOWN,
        .w = known ? known->w : 0, .h = known ? known->h : 0,
    };
}

static void scan_dir(const char *dir, bool recursive, int depth, size_t *capacity)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char path[PATH_MAX];
        if (snprintf(path, sizeof path, "%s/%s", dir, e->d_name) >= (int)sizeof path)
            continue;
        struct stat st;
        if (lstat(path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (recursive && depth < DEPTH_MAX)
                scan_dir(path, recursive, depth + 1, capacity);
        } else if (wanted_file(e->d_name)) {
            if (S_ISLNK(st.st_mode) && (stat(path, &st) != 0 || !S_ISREG(st.st_mode)))
                continue;
            if (S_ISREG(st.st_mode))
                add_entry(path, &st, capacity);
        }
    }
    closedir(d);
}

struct browser_config {
    char *directories;
    bool recursive, steam;
};

static void browser_entry(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)line;
    struct browser_config *config = data;
    if (!key || strcmp(section, "browser") != 0)
        return;
    if (strcmp(key, "directories") == 0) {
        free(config->directories);
        config->directories = strdup(value);
    } else if (strcmp(key, "recursive") == 0) {
        desk_parse_bool(value, &config->recursive);
    } else if (strcmp(key, "steam") == 0) {
        desk_parse_bool(value, &config->steam);
    }
}

static int entry_compare(const void *a, const void *b)
{
    const struct entry *x = a, *y = b;
    int by_name = strcasecmp(x->name, y->name);
    return by_name ? by_name : strcmp(x->path, y->path);
}

static void layer_names(uint64_t key, char *back, char *front, size_t size)
{
    snprintf(back, size, "memory:wallpapers/%016llx/back", (unsigned long long)key);
    snprintf(front, size, "memory:wallpapers/%016llx/front", (unsigned long long)key);
}

static void layers_drop(struct entry *entry)
{
    char back[64], front[64];
    layer_names(entry->key, back, front, sizeof back);
    render_image_drop(back);
    render_image_drop(front);
    entry->layers_ready = false;
}

static void entries_free(void)
{
    for (size_t i = 0; i < g.count; ++i) {
        if (g.entries[i].ready) {
            char name[64];
            snprintf(name, sizeof name, "memory:wallpapers/%016llx", (unsigned long long)g.entries[i].key);
            render_image_drop(name);
            snprintf(name, sizeof name, "memory:wallpapers/%016llx/soft", (unsigned long long)g.entries[i].key);
            render_image_drop(name);
        }
        if (g.entries[i].tile_ready) {
            char name[64];
            snprintf(name, sizeof name, "memory:wallpapers/%016llx/tile", (unsigned long long)g.entries[i].key);
            render_image_drop(name);
        }
        if (g.entries[i].layers_ready)
            layers_drop(&g.entries[i]);
        free(g.entries[i].path);
        free(g.entries[i].title);
    }
    free(g.entries);
    g.entries = NULL;
    g.count = 0;
    ++g.listed;
}

static void queue_push(struct job **queue, struct job *job)
{
    job->next = NULL;
    while (*queue)
        queue = &(*queue)->next;
    *queue = job;
}

static struct job *job_new(enum job_kind kind, const char *path, uint64_t key)
{
    struct job *job = calloc(1, sizeof *job);
    if (!job || !(job->path = strdup(path))) {
        free(job);
        return NULL;
    }
    job->kind = kind;
    job->key = key;
    job->hue = HUE_UNKNOWN;
    return job;
}

static void jobs_free(struct job *job)
{
    while (job) {
        struct job *next = job->next;
        free(job->path);
        free(job->pixels);
        free(job->soft);
        free(job->map);
        free(job->front);
        free(job);
        job = next;
    }
}

static void worker_start(void);

/* The text of the first "key": "..." in text, unescaped, into out; false when
   there's none. */
static bool json_text(const char *text, const char *key, char *out, size_t size)
{
    char quoted[32];
    snprintf(quoted, sizeof quoted, "\"%s\"", key);
    const char *at = text;
    while ((at = strstr(at, quoted))) {
        at += strlen(quoted);
        const char *value = at + strspn(at, " \t\r\n");
        if (*value != ':')
            continue;
        value += 1 + strspn(value + 1, " \t\r\n");
        if (*value != '"')
            continue;
        size_t n = 0;
        for (++value; *value && *value != '"' && n + 5 < size; ++value) {
            unsigned code;
            if (*value != '\\') {
                out[n++] = *value;
            } else if (value[1] == 'u' && sscanf(value + 2, "%4x", &code) == 1 && strnlen(value, 6) == 6) {
                unsigned low;
                value += 5;
                if (code >= 0xD800 && code < 0xDC00 && value[1] == '\\' && value[2] == 'u' &&
                    sscanf(value + 3, "%4x", &low) == 1 && low >= 0xDC00 && low < 0xE000 && strnlen(value, 7) == 7) {
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    value += 6;
                }
                if (code < 0x20 || (code >= 0xD800 && code < 0xE000))
                    code = ' ';
                if (code < 0x80) {
                    out[n++] = (char)code;
                } else if (code < 0x800) {
                    out[n++] = (char)(0xC0 | code >> 6);
                    out[n++] = (char)(0x80 | (code & 63));
                } else if (code < 0x10000) {
                    out[n++] = (char)(0xE0 | code >> 12);
                    out[n++] = (char)(0x80 | (code >> 6 & 63));
                    out[n++] = (char)(0x80 | (code & 63));
                } else {
                    out[n++] = (char)(0xF0 | code >> 18);
                    out[n++] = (char)(0x80 | (code >> 12 & 63));
                    out[n++] = (char)(0x80 | (code >> 6 & 63));
                    out[n++] = (char)(0x80 | (code & 63));
                }
            } else if (value[1]) {
                ++value;
                out[n++] = strchr("bfnrt", *value) ? ' ' : *value;
            }
        }
        out[n] = '\0';
        return n > 0;
    }
    return false;
}

/* The videos in one folder of Workshop items: each item's project.json has
   its title and its file. The others (scenes, web pages) aren't for callia. */
static void scan_workshop(const char *dir, size_t *capacity)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
        char path[PATH_MAX], name[512], title[512];
        if (snprintf(path, sizeof path, "%s/%s/project.json", dir, e->d_name) >= (int)sizeof path)
            continue;
        FILE *file = fopen(path, "r");
        if (!file)
            continue;
        enum { PROJECT_BYTES = 256 << 10 };
        char *text = malloc(PROJECT_BYTES);
        if (text)
            text[fread(text, 1, PROJECT_BYTES - 1, file)] = '\0';
        fclose(file);
        struct stat st;
        bool ok = text && json_text(text, "file", name, sizeof name) && video_is(name) && !strstr(name, "..") &&
                  snprintf(path, sizeof path, "%s/%s/%s", dir, e->d_name, name) < (int)sizeof path &&
                  stat(path, &st) == 0 && S_ISREG(st.st_mode);
        size_t before = g.count;
        if (ok)
            add_entry(path, &st, capacity);
        if (g.count > before && json_text(text, "title", title, sizeof title)) {
            struct entry *entry = &g.entries[before];
            if (asprintf(&entry->title, "%s%s", title, strrchr(name, '.')) < 0)
                entry->title = NULL;
            else
                entry->name = entry->title;
        }
        free(text);
    }
    closedir(d);
}

/* Wallpaper Engine's items, in each of Steam's libraries and where steamcmd
   puts them: what's subscribed to in Steam is there. */
static void scan_steam(size_t *capacity)
{
    static const char *const places[] = {"~/.local/share/Steam", "~/Steam", "~/.steam/steamcmd"};
    char seen[16][PATH_MAX];
    int count = 0;
    for (size_t i = 0; i < sizeof places / sizeof *places; ++i) {
        char *place = desk_expand_home(places[i]);
        if (place)
            snprintf(seen[count++], PATH_MAX, "%s", place);
        free(place);
    }
    char list[PATH_MAX + 64], line[PATH_MAX + 64];
    snprintf(list, sizeof list, "%s/steamapps/libraryfolders.vdf", count ? seen[0] : "");
    FILE *file = fopen(list, "r");
    while (file && count < 16 && fgets(line, sizeof line, file)) {
        char *at = strstr(line, "\"path\""), *start = at ? strchr(at + 6, '"') : NULL;
        char *end = start ? strchr(start + 1, '"') : NULL;
        if (!end || start[1] != '/')
            continue;
        *end = '\0';
        snprintf(seen[count++], PATH_MAX, "%s", start + 1);
    }
    if (file)
        fclose(file);
    /* A library named twice gives each twice, which find() leaves once. */
    for (int i = 0; i < count; ++i) {
        char *dir;
        if (asprintf(&dir, "%s/steamapps/workshop/content/431960", seen[i]) < 0)
            continue;
        scan_workshop(dir, capacity);
        free(dir);
    }
}

/* The wallpapers in [browser] directories, sorted, into g.entries. */
static void find(void)
{
    entries_free();
    struct browser_config config = {.recursive = true, .steam = true};
    char *conf = NULL;
    if (callia_config_directory && asprintf(&conf, "%s/picker.conf", callia_config_directory) < 0)
        conf = NULL;
    if (conf)
        desk_ini_load(conf, browser_entry, &config);
    free(conf);
    const char *list = config.directories ? config.directories : "~/Pictures/Wallpapers";
    size_t capacity = 0;
    char *copy = strdup(list);
    for (char *save = NULL, *part = copy ? strtok_r(copy, ",", &save) : NULL; part; part = strtok_r(NULL, ",", &save)) {
        while (*part == ' ' || *part == '\t')
            ++part;
        size_t length = strlen(part);
        while (length && (part[length - 1] == ' ' || part[length - 1] == '\t'))
            part[--length] = '\0';
        char *dir = desk_expand_home(part);
        if (dir)
            scan_dir(dir, config.recursive, 0, &capacity);
        free(dir);
    }
    free(copy);
    free(config.directories);
    if (config.steam)
        scan_steam(&capacity);
    qsort(g.entries, g.count, sizeof *g.entries, entry_compare);
    /* Two files found twice (a directory listed twice) show once. */
    size_t kept = 0;
    for (size_t i = 0; i < g.count; ++i) {
        if (kept && strcmp(g.entries[kept - 1].path, g.entries[i].path) == 0) {
            free(g.entries[i].path);
            free(g.entries[i].title);
            continue;
        }
        g.entries[kept++] = g.entries[i];
    }
    g.count = kept;
    ++g.listed;
}

static void scan(void)
{
    pthread_mutex_lock(&g.lock);
    jobs_free(g.thumbs);
    jobs_free(g.index);
    g.thumbs = g.index = NULL;
    pthread_mutex_unlock(&g.lock);
    find();
    g.scanned = true;

    /* What has no hue or shape yet gets indexed in the background. */
    worker_start();
    pthread_mutex_lock(&g.lock);
    for (size_t i = 0; i < g.count; ++i) {
        if (g.entries[i].hue != HUE_UNKNOWN && g.entries[i].w > 0)
            continue;
        struct job *job = job_new(JOB_INDEX, g.entries[i].path, g.entries[i].key);
        if (job)
            queue_push(&g.index, job);
    }
    pthread_cond_signal(&g.wake);
    pthread_mutex_unlock(&g.lock);
    /* Every wallpaper's subject and depth, ahead of its first change. */
    for (size_t i = 0; detect_ready() && i < g.count; ++i) {
        if (!detected(g.entries[i].key)) {
            detect_spawn(NULL);
            break;
        }
    }
}

/* The worker's pixel work */

/* Area-average shrink of premultiplied RGBA. */
static unsigned char *shrink(const unsigned char *src, int sw, int sh, int dw, int dh)
{
    unsigned char *dst = malloc((size_t)dw * dh * 4);
    if (!dst)
        return NULL;
    for (int y = 0; y < dh; ++y) {
        int y0 = (int)((int64_t)y * sh / dh), y1 = (int)((int64_t)(y + 1) * sh / dh);
        if (y1 <= y0)
            y1 = y0 + 1;
        for (int x = 0; x < dw; ++x) {
            int x0 = (int)((int64_t)x * sw / dw), x1 = (int)((int64_t)(x + 1) * sw / dw);
            if (x1 <= x0)
                x1 = x0 + 1;
            uint32_t sum[4] = {0};
            for (int yy = y0; yy < y1; ++yy) {
                const unsigned char *p = src + ((size_t)yy * sw + x0) * 4;
                for (int xx = x0; xx < x1; ++xx, p += 4) {
                    sum[0] += p[0], sum[1] += p[1], sum[2] += p[2], sum[3] += p[3];
                }
            }
            uint32_t n = (uint32_t)((y1 - y0) * (x1 - x0));
            unsigned char *q = dst + ((size_t)y * dw + x) * 4;
            for (int c = 0; c < 4; ++c)
                q[c] = (unsigned char)((sum[c] + n / 2) / n);
        }
    }
    return dst;
}

/* A few box blurs, horizontally then vertically, which look Gaussian. */
static void blur(unsigned char *pixels, int w, int h, int radius, int passes)
{
    unsigned char *line = malloc((size_t)(w > h ? w : h) * 4);
    if (!line)
        return;
    for (int pass = 0; pass < passes; ++pass) {
        for (int axis = 0; axis < 2; ++axis) {
            int count = axis ? w : h, length = axis ? h : w;
            size_t step = axis ? (size_t)w * 4 : 4, stride = axis ? 4 : (size_t)w * 4;
            for (int i = 0; i < count; ++i) {
                unsigned char *base = pixels + (size_t)i * stride;
                for (int j = 0; j < length; ++j) {
                    uint32_t sum[4] = {0}, n = 0;
                    for (int k = j - radius; k <= j + radius; ++k) {
                        int at = k < 0 ? 0 : k >= length ? length - 1 : k;
                        const unsigned char *p = base + (size_t)at * step;
                        sum[0] += p[0], sum[1] += p[1], sum[2] += p[2], sum[3] += p[3];
                        ++n;
                    }
                    for (int c = 0; c < 4; ++c)
                        line[(size_t)j * 4 + c] = (unsigned char)(sum[c] / n);
                }
                for (int j = 0; j < length; ++j)
                    memcpy(base + (size_t)j * step, line + (size_t)j * 4, 4);
            }
        }
    }
    free(line);
}

/* The hue most of its colourful pixels share, in 30° steps; or neutral. */
static int dominant_hue(const unsigned char *pixels, int w, int h)
{
    double bins[12] = {0}, total = 0;
    size_t samples = 0;
    for (int y = 0; y < h; y += 3) {
        for (int x = 0; x < w; x += 3) {
            const unsigned char *p = pixels + ((size_t)y * w + x) * 4;
            if (p[3] < 128)
                continue;
            double r = p[0] / 255.0, gg = p[1] / 255.0, b = p[2] / 255.0;
            double max = fmax(r, fmax(gg, b)), min = fmin(r, fmin(gg, b)), chroma = max - min;
            ++samples;
            if (chroma < 0.12 || max < 0.15)
                continue;
            double hue = max == r ? fmod((gg - b) / chroma + 6, 6) : max == gg ? (b - r) / chroma + 2 : (r - gg) / chroma + 4;
            int bin = (int)(hue * 2) % 12; /* 60° per unit, 30° bins. */
            double weight = chroma * (chroma / max);
            bins[bin] += weight;
            total += weight;
        }
    }
    if (!samples || total / (double)samples < 0.03)
        return HUE_NEUTRAL;
    int best = 0;
    for (int i = 1; i < 12; ++i)
        if (bins[i] > bins[best])
            best = i;
    return best * 30 + 15;
}

static bool jpeg_write(const char *path, const unsigned char *rgba, int w, int h)
{
    char temporary[PATH_MAX + 16];
    snprintf(temporary, sizeof temporary, "%s.%d.tmp", path, (int)getpid());
    FILE *file = fopen(temporary, "wb");
    if (!file)
        return false;
    struct jpeg_compress_struct c;
    struct jpeg_error_mgr err;
    c.err = jpeg_std_error(&err);
    jpeg_create_compress(&c);
    jpeg_stdio_dest(&c, file);
    c.image_width = (JDIMENSION)w;
    c.image_height = (JDIMENSION)h;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, 90, TRUE);
    jpeg_start_compress(&c, TRUE);
    unsigned char *row = malloc((size_t)w * 3);
    while (row && c.next_scanline < c.image_height) {
        const unsigned char *p = rgba + (size_t)c.next_scanline * w * 4;
        for (int x = 0; x < w; ++x) /* Premultiplied: over black. */
            row[x * 3] = p[x * 4], row[x * 3 + 1] = p[x * 4 + 1], row[x * 3 + 2] = p[x * 4 + 2];
        JSAMPROW rows[1] = {row};
        jpeg_write_scanlines(&c, rows, 1);
    }
    bool ok = row != NULL;
    if (ok)
        jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    free(row);
    ok = fclose(file) == 0 && ok;
    if (ok && rename(temporary, path) == 0)
        return true;
    unlink(temporary);
    return false;
}

static bool load(const char *path, DeskImage *image, size_t max, char *error, size_t size)
{
    if (video_is(path)) { /* Its poster frame stands for it. */
        unsigned char *pixels;
        int w, h;
        if (!video_poster(path, &pixels, &w, &h, max, error, size))
            return false;
        *image = (DeskImage){.width = (uint32_t)w, .height = (uint32_t)h, .pixels = pixels, .orientation = 1};
        return true;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        snprintf(error, size, "can't open %s: %s", path, strerror(errno));
        return false;
    }
    bool ok = desk_image_load(file, image, max, DESK_IMAGE_SHRINK, error, size);
    fclose(file);
    return ok;
}

/* The transition's map */

#define MAP_W 960

static float hash2(int x, int y, int seed)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xffffff) / (float)0xffffff;
}

static float value_noise(float x, float y, int seed)
{
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
    float a = hash2(ix, iy, seed), b = hash2(ix + 1, iy, seed), c = hash2(ix, iy + 1, seed), d = hash2(ix + 1, iy + 1, seed);
    return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

static float fbm(float x, float y, int seed)
{
    float sum = 0, amplitude = 0.5f, total = 0;
    for (int octave = 0; octave < 5; ++octave) {
        sum += value_noise(x, y, seed + octave * 17) * amplitude;
        total += amplitude;
        x *= 2.03f, y *= 2.03f, amplitude *= 0.5f;
    }
    return sum / total;
}

/* Chamfer distance from the seeds (dist 0), in two passes. */
static void distance(float *d, int w, int h)
{
    const float a = 1.0f, b = 1.4142f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float *p = &d[(size_t)y * w + x];
            if (x > 0) *p = fminf(*p, p[-1] + a);
            if (y > 0) {
                *p = fminf(*p, p[-w] + a);
                if (x > 0) *p = fminf(*p, p[-w - 1] + b);
                if (x < w - 1) *p = fminf(*p, p[-w + 1] + b);
            }
        }
    for (int y = h - 1; y >= 0; --y)
        for (int x = w - 1; x >= 0; --x) {
            float *p = &d[(size_t)y * w + x];
            if (x < w - 1) *p = fminf(*p, p[1] + a);
            if (y < h - 1) {
                *p = fminf(*p, p[w] + a);
                if (x < w - 1) *p = fminf(*p, p[w + 1] + b);
                if (x > 0) *p = fminf(*p, p[w - 1] + b);
            }
        }
}

/* A grey map at w by h, 0 to 1: averaged down, or smoothly up. False when
   there's none. */
static bool grey_load(const char *path, float *out, int w, int h)
{
    DeskImage image = {0};
    char error[160];
    if (access(path, F_OK) != 0 || !load(path, &image, FULL_BYTES, error, sizeof error))
        return false;
    int sw = (int)image.width, sh = (int)image.height;
    if (sw > w && sh > h) {
        unsigned char *small = shrink(image.pixels, sw, sh, w, h);
        free(image.pixels);
        if (!small)
            return false;
        image.pixels = small;
        sw = w, sh = h;
    }
    for (int y = 0; y < h; ++y) {
        float fy = fmaxf(0, fminf((float)(sh - 1), ((float)y + 0.5f) * (float)sh / (float)h - 0.5f));
        int y0 = (int)fy, y1 = y0 + 1 < sh ? y0 + 1 : y0;
        for (int x = 0; x < w; ++x) {
            float fx = fmaxf(0, fminf((float)(sw - 1), ((float)x + 0.5f) * (float)sw / (float)w - 0.5f));
            int x0 = (int)fx, x1 = x0 + 1 < sw ? x0 + 1 : x0;
#define P(xx, yy) (image.pixels[((size_t)(yy) * sw + (xx)) * 4] / 255.0f)
            float top = P(x0, y0) + (P(x1, y0) - P(x0, y0)) * (fx - (float)x0);
            float bottom = P(x0, y1) + (P(x1, y1) - P(x0, y1)) * (fx - (float)x0);
#undef P
            out[(size_t)y * w + x] = top + (bottom - top) * (fy - (float)y0);
        }
    }
    free(image.pixels);
    return true;
}

/* A foreground of nothing or everything isn't one. */
static bool stands_out(const float *mask, size_t count)
{
    double covered = 0;
    for (size_t i = 0; i < count; ++i)
        covered += mask[i];
    return covered > 0.002 * (double)count && covered < 0.9 * (double)count;
}

/* What's in front, 0 to 1, into mask, and how near everything is into depth:
   the subject, or in a picture without one (a landscape) what's nearer than
   the depth that splits it best in two (Otsu's). False when neither is known;
   *deep says whether depth is. */
static bool foreground(uint64_t key, float *mask, float *depth, int w, int h, bool *deep)
{
    size_t count = (size_t)w * h;
    char path[PATH_MAX];
    depth_path(path, sizeof path, key);
    *deep = grey_load(path, depth, w, h);
    mask_path(path, sizeof path, key);
    if (grey_load(path, mask, w, h) && stands_out(mask, count))
        return true;
    if (*deep) {
        double bins[64] = {0}, sum = 0;
        for (size_t i = 0; i < count; ++i)
            ++bins[(int)(fmaxf(0, fminf(1, depth[i])) * 63)];
        for (int i = 0; i < 64; ++i)
            sum += i * bins[i];
        double under = 0, under_sum = 0, best = -1;
        int split = 32;
        for (int i = 0; i < 63; ++i) {
            under += bins[i];
            under_sum += i * bins[i];
            double over = (double)count - under;
            if (under <= 0 || over <= 0)
                continue;
            double apart = under_sum / under - (sum - under_sum) / over;
            double between = under * over * apart * apart;
            if (between > best)
                best = between, split = i;
        }
        float at = ((float)split + 1) / 64;
        for (size_t i = 0; i < count; ++i) {
            float t = fmaxf(0, fminf(1, (depth[i] - at + 0.04f) / 0.08f));
            mask[i] = t * t * (3 - 2 * t);
        }
        if (stands_out(mask, count))
            return true;
    }
    memset(mask, 0, count * sizeof *mask);
    return false;
}

/* RGBA: r the edges, g when each pixel is revealed (0 to 0.95; what's in
   front first, then outward in noisy blots), b what's in front (or without
   it known, the blot revealed first), a how near it is (or without that
   known, nearer the lower it is, as a floor or a field would be). */
static void make_map(struct job *job, const DeskImage *image)
{
    int w = MAP_W < (int)image->width ? MAP_W : (int)image->width;
    int h = (int)fmax(1, round((double)w * image->height / image->width));
    unsigned char *small = shrink(image->pixels, (int)image->width, (int)image->height, w, h);
    float *lum = malloc((size_t)w * h * sizeof *lum), *dist = malloc((size_t)w * h * sizeof *dist);
    float *mask = calloc((size_t)w * h, sizeof *mask);
    float *depth = malloc((size_t)w * h * sizeof *depth);
    unsigned char *map = malloc((size_t)w * h * 4);
    if (!small || !lum || !dist || !mask || !depth || !map)
        goto done;
    for (size_t i = 0; i < (size_t)w * h; ++i)
        lum[i] = (0.2126f * small[i * 4] + 0.7152f * small[i * 4 + 1] + 0.0722f * small[i * 4 + 2]) / 255.0f;
    bool deep, subject = foreground(job->key, mask, depth, w, h, &deep);
    /* Edges: Sobel on the luminance, scaled by a high percentile. */
    float *edge = dist; /* Borrowed until the distance needs it. */
    float peak = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int x0 = x > 0 ? x - 1 : x, x1 = x < w - 1 ? x + 1 : x, y0 = y > 0 ? y - 1 : y, y1 = y < h - 1 ? y + 1 : y;
#define L(xx, yy) lum[(size_t)(yy) * w + (xx)]
            float gx = L(x1, y0) + 2 * L(x1, y) + L(x1, y1) - L(x0, y0) - 2 * L(x0, y) - L(x0, y1);
            float gy = L(x0, y1) + 2 * L(x, y1) + L(x1, y1) - L(x0, y0) - 2 * L(x, y0) - L(x1, y0);
#undef L
            float m = sqrtf(gx * gx + gy * gy);
            edge[(size_t)y * w + x] = m;
            peak = fmaxf(peak, m);
        }
    int histogram[256] = {0};
    for (size_t i = 0; i < (size_t)w * h; ++i)
        histogram[peak > 0 ? (int)(edge[i] / peak * 255) : 0]++;
    size_t seen = 0, at = 255;
    for (int i = 255; i >= 0; --i) {
        seen += (size_t)histogram[i];
        if (seen >= (size_t)w * h / 12) { /* The strongest twelfth are lines. */
            at = (size_t)i;
            break;
        }
    }
    float threshold = peak * (float)at / 255.0f;
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        float e = threshold > 0 ? (edge[i] - threshold * 0.6f) / (threshold * 1.2f) : 0;
        e = fmaxf(0, fminf(1, e));
        map[i * 4] = (unsigned char)(e * e * (3 - 2 * e) * 255);
        map[i * 4 + 2] = (unsigned char)(mask[i] * 255);
        float near = deep ? depth[i] : 0.1f + 0.8f * (float)(i / (size_t)w) / (float)h;
        map[i * 4 + 3] = (unsigned char)(fmaxf(0, fminf(1, near)) * 255);
    }
    /* Reveal times: the distance from the subject (or the middle), bent by
       noise so the front advances in blots. */
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            size_t i = (size_t)y * w + x;
            bool seed = subject ? mask[i] > 0.5f
                                : hypotf((float)(x - w / 2) / (float)w, (float)(y - h / 2) / (float)w) < 0.04f;
            dist[i] = seed ? 0 : 1e9f;
        }
    distance(dist, w, h);
    int seed = (int)(job->key & 0xffff);
    float lo = 1e9f, hi = -1e9f;
    float scale = 4.0f / (float)w;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            size_t i = (size_t)y * w + x;
            float n = fbm((float)x * scale, (float)y * scale, seed);
            float n2 = fbm((float)x * scale * 4, (float)y * scale * 4, seed + 101);
            float n3 = fbm((float)x * scale * 14, (float)y * scale * 14, seed + 202);
            float v = dist[i] / (float)w + 0.5f * (n - 0.5f) + 0.16f * (n2 - 0.5f) + 0.035f * (n3 - 0.5f);
            dist[i] = v;
            if (mask[i] <= 0.5f) {
                lo = fminf(lo, v);
                hi = fmaxf(hi, v);
            }
        }
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        float patch = fbm((float)(i % (size_t)w) * scale * 5, (float)(i / (size_t)w) * scale * 5, seed + 303);
        float t = mask[i] > 0.5f ? 0.02f + 0.08f * fmaxf(0, fminf(1, (patch - 0.25f) * 2))
                                 : 0.12f + 0.83f * (hi > lo ? (dist[i] - lo) / (hi - lo) : 0.5f);
        map[i * 4 + 1] = (unsigned char)(fmaxf(0, fminf(0.95f, t)) * 255);
        /* No cut-out: what's revealed first, a blot in the middle, stands in
           for the subject that the transitions start from. */
        if (!subject && hi > lo) {
            float v = 1 - fmaxf(0, fminf(1, ((dist[i] - lo) / (hi - lo) - 0.12f) / 0.06f));
            map[i * 4 + 2] = (unsigned char)(v * v * (3 - 2 * v) * 255);
        }
    }
    job->map = map;
    job->map_w = w;
    job->map_h = h;
    map = NULL;
done:
    free(small);
    free(lum);
    free(dist);
    free(mask);
    free(depth);
    free(map);
}

/* A hole in a picture filled from around it: averaged down a level at a time,
   counting only what's known, and back up where it isn't. */
static void fill_holes(float *rgbw, int w, int h)
{
    if (w <= 1 && h <= 1)
        return;
    int hw = (w + 1) / 2, hh = (h + 1) / 2;
    float *half = calloc((size_t)hw * hh * 4, sizeof *half);
    if (!half)
        return;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float *p = rgbw + ((size_t)y * w + x) * 4;
            float *q = half + ((size_t)(y / 2) * hw + x / 2) * 4;
            for (int c = 0; c < 3; ++c)
                q[c] += p[c] * p[3];
            q[3] += p[3];
        }
    for (size_t i = 0; i < (size_t)hw * hh; ++i) {
        float *q = half + i * 4;
        for (int c = 0; c < 3 && q[3] > 0; ++c)
            q[c] /= q[3];
        q[3] = fminf(1, q[3]);
    }
    fill_holes(half, hw, hh);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float *p = rgbw + ((size_t)y * w + x) * 4;
            if (p[3] >= 1)
                continue;
            /* Between the four nearest, so the fill is smooth. */
            float fx = ((float)x + 0.5f) / 2 - 0.5f, fy = ((float)y + 0.5f) / 2 - 0.5f;
            int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
            float tx = fx - (float)x0, ty = fy - (float)y0;
            int xa = x0 < 0 ? 0 : x0, xb = x0 + 1 >= hw ? hw - 1 : x0 + 1;
            int ya = y0 < 0 ? 0 : y0, yb = y0 + 1 >= hh ? hh - 1 : y0 + 1;
            for (int c = 0; c < 3; ++c) {
#define H(xx, yy) half[((size_t)(yy) * hw + (xx)) * 4 + c]
                float top = H(xa, ya) + (H(xb, ya) - H(xa, ya)) * tx, bottom = H(xa, yb) + (H(xb, yb) - H(xa, yb)) * tx;
#undef H
                p[c] = p[c] * p[3] + (top + (bottom - top) * ty) * (1 - p[3]);
            }
            p[3] = 1;
        }
    free(half);
}

/* The thumbnail in two: what's in front on its own, and behind it the
   picture with that filled in, for when the two move apart. */
static void make_layers(struct job *job)
{
    char cached[PATH_MAX], error[160];
    thumb_path(cached, sizeof cached, job->key);
    DeskImage image = {0};
    if (!load(cached, &image, FULL_BYTES, error, sizeof error))
        return; /* Asked for again once there's a thumbnail. */
    int w = (int)image.width, h = (int)image.height;
    size_t count = (size_t)w * h;
    float *mask = malloc(count * sizeof *mask), *depth = malloc(count * sizeof *depth);
    float *near = malloc(count * sizeof *near), *behind = malloc(count * 4 * sizeof *behind);
    unsigned char *front = malloc(count * 4);
    bool deep;
    if (!mask || !depth || !near || !behind || !front || !foreground(job->key, mask, depth, w, h, &deep))
        goto done;
    /* Filled a little past its edge, where its colours still show. */
    for (size_t i = 0; i < count; ++i)
        near[i] = mask[i] > 0.08f ? 0 : 1e9f;
    distance(near, w, h);
    for (size_t i = 0; i < count; ++i) {
        for (int c = 0; c < 3; ++c)
            behind[i * 4 + c] = image.pixels[i * 4 + c];
        behind[i * 4 + 3] = fmaxf(0, fminf(1, (near[i] - 4) / 4));
        float a = fmaxf(0, fminf(1, (mask[i] - 0.3f) / 0.55f)); /* Drawn in: no rim of the background's colour. */
        a = a * a * (3 - 2 * a);
        for (int c = 0; c < 3; ++c)
            front[i * 4 + c] = (unsigned char)(image.pixels[i * 4 + c] * a + 0.5f);
        front[i * 4 + 3] = (unsigned char)(a * 255 + 0.5f);
    }
    fill_holes(behind, w, h);
    for (size_t i = 0; i < count; ++i)
        for (int c = 0; c < 3; ++c)
            image.pixels[i * 4 + c] = (unsigned char)(fmaxf(0, fminf(255, behind[i * 4 + c])) + 0.5f);
    /* Where it starts, down from the top: the first row with a hundredth of
       the picture's width of it. */
    int top = 0;
    for (; top < h; ++top) {
        int across = 0;
        for (int x = 0; x < w; ++x)
            across += mask[(size_t)top * w + x] > 0.5f;
        if (across * 100 >= w)
            break;
    }
    job->top = (float)top / (float)h;
    job->pixels = image.pixels;
    job->front = front;
    job->width = w;
    job->height = h;
    image.pixels = NULL;
    front = NULL;
done:
    free(image.pixels);
    free(mask);
    free(depth);
    free(near);
    free(behind);
    free(front);
}

/* detect.c's work: the maps every wallpaper is without, or only's. The
   depths first, which are quick; then the subjects, one by one as there's
   memory for them. Return the process's status. */
int gallery_detect(const char *only)
{
    g.cache_dir = cache_dir();
    if (!g.cache_dir || desk_mkdirs(g.cache_dir, 0700) != 0)
        return 1;
    struct stat st;
    if (only) {
        size_t capacity = 0;
        if (stat(only, &st) == 0 && S_ISREG(st.st_mode))
            add_entry(only, &st, &capacity);
    } else {
        find();
    }
    bool subjects = detect_subjects_fit();
    int status = 0;
    for (int pass = 0; pass < (subjects ? 2 : 1); ++pass) {
        bool subject = pass == 1;
        long long total = (long long)g.count, done = 0;
        char path[PATH_MAX], error[160];
        DetectModel *model = NULL;
        bool opened = false;
        for (size_t i = 0; i < g.count; ++i, ++done) {
            struct entry *e = &g.entries[i];
            (subject ? mask_path : depth_path)(path, sizeof path, e->key);
            if (access(path, F_OK) == 0)
                continue;
            if (subject)
                detect_wait_for_memory(done, total);
            /* The two halves of "working": a subject is most of the time. */
            detect_status(subject ? "working" : "depths", done, total, NULL);
            if (!opened) {
                model = detect_open(subject);
                opened = true;
                if (!model) {
                    status = 1;
                    break;
                }
            }
            DeskImage image = {0};
            if (!load(e->path, &image, FULL_BYTES, error, sizeof error)) {
                fprintf(stderr, "callia-picker: detect: %s\n", error);
                continue;
            }
            int pw = (int)image.width, ph = (int)image.height;
            if (pw > 2560) { /* More than either model sees. */
                int sh = (int)fmax(1, round(2560.0 * ph / pw));
                unsigned char *small = shrink(image.pixels, pw, ph, 2560, sh);
                if (small) {
                    free(image.pixels);
                    image.pixels = small;
                    pw = 2560, ph = sh;
                }
            }
            int w = subject ? MASK_W : MASK_W / 2, h = (int)fmax(1, round((double)w * ph / pw));
            unsigned char *grey = detect_run(model, image.pixels, pw, ph, w, h);
            free(image.pixels);
            unsigned char *rgba = grey ? malloc((size_t)w * h * 4) : NULL;
            for (size_t k = 0; rgba && k < (size_t)w * h; ++k)
                rgba[k * 4] = rgba[k * 4 + 1] = rgba[k * 4 + 2] = grey[k], rgba[k * 4 + 3] = 255;
            if (!rgba || !jpeg_write(path, rgba, w, h))
                status = 1;
            free(rgba);
            free(grey);
        }
        detect_close(model);
    }
    entries_free();
    free(g.cache_dir);
    g.cache_dir = NULL;
    return status;
}

static void work(struct job *job)
{
    DeskImage image = {0};
    if (job->kind == JOB_LAYERS) {
        make_layers(job);
        return;
    }
    if (job->kind == JOB_FULL) {
        struct stat st;
        if (stat(job->path, &st) == 0)
            job->key = file_key(job->path, &st);
        if (load(job->path, &image, FULL_BYTES, job->error, sizeof job->error)) {
            job->pixels = image.pixels;
            job->width = (int)image.width;
            job->height = (int)image.height;
            make_map(job, &image);
            /* Frosted glass: small, stretched by the GPU. The main thread
               blurs it, as [style] blur says, and again when that changes. */
            job->soft_w = 256 < (int)image.width ? 256 : (int)image.width;
            job->soft_h = (int)fmax(1, round((double)job->soft_w * image.height / image.width));
            job->soft = shrink(image.pixels, (int)image.width, (int)image.height, job->soft_w, job->soft_h);
        }
        return;
    }
    if (job->kind == JOB_TILE) {
        char tile[PATH_MAX], ignored[160];
        tile_path(tile, sizeof tile, job->key);
        if (load(tile, &image, FULL_BYTES, ignored, sizeof ignored)) {
            job->pixels = image.pixels;
            job->width = (int)image.width;
            job->height = (int)image.height;
            return;
        }
        /* None yet: the thumbnail, made as for one, shrunk to a tile. */
    }
    char cached[PATH_MAX];
    thumb_path(cached, sizeof cached, job->key);
    char ignored[160];
    bool from_cache = load(cached, &image, FULL_BYTES, ignored, sizeof ignored);
    if (!from_cache) {
        if (!load(job->path, &image, FULL_BYTES, job->error, sizeof job->error))
            return;
        double fit = fmin(1.0, fmin((double)THUMB_W / image.width, (double)THUMB_H / image.height));
        int w = (int)fmax(1, round(image.width * fit)), h = (int)fmax(1, round(image.height * fit));
        if (w != (int)image.width || h != (int)image.height) {
            unsigned char *small = shrink(image.pixels, (int)image.width, (int)image.height, w, h);
            free(image.pixels);
            image.pixels = small;
            image.width = (uint32_t)w;
            image.height = (uint32_t)h;
            if (!small) {
                snprintf(job->error, sizeof job->error, "out of memory");
                return;
            }
        }
        if (!job->outside && g.cache_dir && desk_mkdirs(g.cache_dir, 0700) == 0)
            jpeg_write(cached, image.pixels, w, h);
    }
    job->hue = dominant_hue(image.pixels, (int)image.width, (int)image.height);
    job->size_w = (int)image.width;
    job->size_h = (int)image.height;
    if (job->kind == JOB_THUMB) {
        job->soft_w = SOFT_W;
        job->soft_h = (int)fmax(1, round((double)SOFT_W * image.height / image.width));
        job->soft = shrink(image.pixels, (int)image.width, (int)image.height, job->soft_w, job->soft_h);
        if (job->soft)
            blur(job->soft, job->soft_w, job->soft_h, 2, 3);
        job->pixels = image.pixels;
        job->width = (int)image.width;
        job->height = (int)image.height;
    } else if (job->kind == JOB_TILE) {
        double fit = fmin(1.0, fmin((double)TILE_W / image.width, (double)TILE_H / image.height));
        int w = (int)fmax(1, round(image.width * fit)), h = (int)fmax(1, round(image.height * fit));
        unsigned char *small = shrink(image.pixels, (int)image.width, (int)image.height, w, h);
        free(image.pixels);
        if (!small) {
            snprintf(job->error, sizeof job->error, "out of memory");
            return;
        }
        char tile[PATH_MAX];
        tile_path(tile, sizeof tile, job->key);
        if (!job->outside && g.cache_dir && desk_mkdirs(g.cache_dir, 0700) == 0)
            jpeg_write(tile, small, w, h);
        job->pixels = small;
        job->width = w;
        job->height = h;
    } else {
        free(image.pixels);
    }
}

static void *worker(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&g.lock);
    for (;;) {
        while (!g.quit && !g.urgent && !g.thumbs && !g.index)
            pthread_cond_wait(&g.wake, &g.lock);
        if (g.quit)
            break;
        struct job **queue = g.urgent ? &g.urgent : g.thumbs ? &g.thumbs : &g.index;
        struct job *job = *queue;
        *queue = job->next;
        pthread_mutex_unlock(&g.lock);
        work(job);
        pthread_mutex_lock(&g.lock);
        queue_push(&g.done, job);
        char byte = 1;
        if (write(g.pipe[1], &byte, 1) < 0) {
            /* Full: the main thread has a wake-up waiting already. */
        }
    }
    pthread_mutex_unlock(&g.lock);
    return NULL;
}

static void worker_start(void)
{
    if (g.started)
        return;
    if (pipe2(g.pipe, O_NONBLOCK | O_CLOEXEC) != 0)
        return;
    if (pthread_create(&g.thread, NULL, worker, NULL) != 0) {
        close(g.pipe[0]);
        close(g.pipe[1]);
        g.pipe[0] = g.pipe[1] = -1;
        return;
    }
    g.started = true;
}

/* The main thread's side */

static struct entry *find_key(uint64_t key)
{
    for (size_t i = 0; i < g.count; ++i)
        if (g.entries[i].key == key)
            return &g.entries[i];
    return NULL;
}

static struct entry *find_path(const char *path)
{
    for (size_t i = 0; i < g.count; ++i)
        if (strcmp(g.entries[i].path, path) == 0)
            return &g.entries[i];
    return NULL;
}

static void image_names(uint64_t key, char *name, char *soft, size_t size)
{
    snprintf(name, size, "memory:wallpapers/%016llx", (unsigned long long)key);
    snprintf(soft, size, "memory:wallpapers/%016llx/soft", (unsigned long long)key);
}

/* Keep RESIDENT thumbnails at most, dropping the longest unused. */
static void evict(void)
{
    size_t ready = 0;
    for (size_t i = 0; i < g.count; ++i)
        ready += g.entries[i].ready;
    while (ready > RESIDENT) {
        struct entry *oldest = NULL;
        for (size_t i = 0; i < g.count; ++i)
            if (g.entries[i].ready && (!oldest || g.entries[i].used < oldest->used))
                oldest = &g.entries[i];
        if (!oldest)
            break;
        char name[64], soft[64];
        image_names(oldest->key, name, soft, sizeof name);
        render_image_drop(name);
        render_image_drop(soft);
        oldest->ready = false;
        --ready;
    }
    size_t tiles = 0;
    for (size_t i = 0; i < g.count; ++i)
        tiles += g.entries[i].tile_ready;
    while (tiles > RESIDENT_TILES) {
        struct entry *oldest = NULL;
        for (size_t i = 0; i < g.count; ++i)
            if (g.entries[i].tile_ready && (!oldest || g.entries[i].tile_used < oldest->tile_used))
                oldest = &g.entries[i];
        if (!oldest)
            break;
        char name[64];
        snprintf(name, sizeof name, "memory:wallpapers/%016llx/tile", (unsigned long long)oldest->key);
        render_image_drop(name);
        oldest->tile_ready = false;
        --tiles;
    }
    size_t layered = 0;
    for (size_t i = 0; i < g.count; ++i)
        layered += g.entries[i].layers_ready;
    for (; layered > RESIDENT_LAYERS; --layered) {
        struct entry *oldest = NULL;
        for (size_t i = 0; i < g.count; ++i)
            if (g.entries[i].layers_ready && (!oldest || g.entries[i].layers_used < oldest->layers_used))
                oldest = &g.entries[i];
        layers_drop(oldest);
    }
}

/* Thumbnails not drawn or asked for in a minute go (the picker's closed):
   about 4 MB each on the GPU, and the JPEG in the cache makes them again
   quickly when it opens. */
#define THUMB_SECONDS 60

void gallery_trim(void)
{
    double now = now_seconds();
    bool dropped = false;
    for (size_t i = 0; i < g.count; ++i) {
        struct entry *e = &g.entries[i];
        if (e->tile_ready) {
            char tile[64];
            snprintf(tile, sizeof tile, "memory:wallpapers/%016llx/tile", (unsigned long long)e->key);
            double drawn = render_image_drawn(tile), last = drawn > e->tile_used ? drawn : e->tile_used;
            if (now - last >= THUMB_SECONDS) {
                render_image_drop(tile);
                e->tile_ready = false;
                dropped = true;
            }
        }
        if (e->layers_ready) {
            char back[64], front[64];
            layer_names(e->key, back, front, sizeof back);
            double drawn = render_image_drawn(back), last = drawn > e->layers_used ? drawn : e->layers_used;
            if (now - last >= THUMB_SECONDS) {
                layers_drop(e);
                dropped = true;
            }
        }
        if (!e->ready)
            continue;
        char name[64], soft[64];
        image_names(e->key, name, soft, sizeof name);
        double last = e->used;
        double drawn = render_image_drawn(name), soft_drawn = render_image_drawn(soft);
        last = drawn > last ? drawn : last;
        last = soft_drawn > last ? soft_drawn : last;
        if (now - last < THUMB_SECONDS)
            continue;
        render_image_drop(name);
        render_image_drop(soft);
        e->ready = false;
        dropped = true;
    }
    if (dropped)
        services_changed(WATCH_GALLERY); /* What showed them builds again, asking anew. */
}

/* The frosted glass's backdrops before their blur: the newest two, the
   wallpaper and the one it fades from, so a new [style] blur redoes them. */
static struct soft {
    char name[80];
    unsigned char *pixels;
    int width, height;
} softs[2];
static float soft_blur = 0.35f;

/* [style] blur, 0 to 1, as the box blur's radius in the backdrop's pixels:
   three passes of radius r spread as a Gaussian of sigma sqrt(r * r + r).
   0 leaves only what the GPU's stretch smooths; 1 spreads each colour
   over about a twentieth of the screen's width. */
static int soft_radius(int width)
{
    double sigma = 8 * soft_blur * width / 256.0;
    return (int)round(sqrt(sigma * sigma + 0.25) - 0.5);
}

static bool soft_put(const struct soft *soft)
{
    size_t bytes = (size_t)soft->width * (size_t)soft->height * 4;
    unsigned char *pixels = malloc(bytes);
    if (!pixels)
        return false;
    memcpy(pixels, soft->pixels, bytes);
    int radius = soft_radius(soft->width);
    if (radius > 0)
        blur(pixels, soft->width, soft->height, radius, 3);
    bool put = render_image_put(soft->name, pixels, soft->width, soft->height);
    free(pixels);
    return put;
}

/* The job's backdrop, kept unblurred and put blurred under the name. */
static bool soft_keep(const char *name, struct job *job)
{
    struct soft *oldest = &softs[1];
    free(oldest->pixels);
    softs[1] = softs[0];
    softs[0] = (struct soft){.pixels = job->soft, .width = job->soft_w, .height = job->soft_h};
    snprintf(softs[0].name, sizeof softs[0].name, "%s", name);
    job->soft = NULL; /* Kept here now. */
    return soft_put(&softs[0]);
}

bool gallery_blur(float amount)
{
    if (amount == soft_blur)
        return false;
    soft_blur = amount;
    bool redone = false;
    for (size_t i = 0; i < sizeof softs / sizeof *softs; ++i) {
        if (softs[i].pixels && render_image_known(softs[i].name))
            redone |= soft_put(&softs[i]);
    }
    return redone;
}

void gallery_dispatch(bool readable)
{
    if (!readable || g.pipe[0] < 0)
        return;
    char bytes[256];
    while (read(g.pipe[0], bytes, sizeof bytes) > 0)
        ;
    pthread_mutex_lock(&g.lock);
    struct job *done = g.done;
    g.done = NULL;
    pthread_mutex_unlock(&g.lock);
    bool changed = false;
    for (struct job *job = done; job; job = job->next) {
        if (job->kind == JOB_FULL) {
            char name[64] = "", map[80] = "", soft[80] = "";
            if (job->pixels) {
                snprintf(name, sizeof name, "memory:wallpaper/%u", ++g.full_serial);
                if (!render_image_put(name, job->pixels, job->width, job->height))
                    name[0] = '\0';
            }
            if (name[0] && job->map) {
                snprintf(map, sizeof map, "%s/map", name);
                if (!render_image_put(map, job->map, job->map_w, job->map_h))
                    map[0] = '\0';
            }
            if (name[0] && job->soft) {
                snprintf(soft, sizeof soft, "%s/soft", name);
                if (!soft_keep(soft, job))
                    soft[0] = '\0';
            }
            if (g.full_ready)
                g.full_ready(job->path, name[0] ? name : NULL, map[0] ? map : NULL, soft[0] ? soft : NULL,
                             name[0] ? NULL : job->error[0] ? job->error : "out of memory");
            /* Its subject and depth, for next time. */
            if (name[0] && detect_ready() && !detected(job->key))
                detect_spawn(job->path);
            continue;
        }
        struct entry *entry = find_key(job->key);
        if (!entry)
            continue;
        if (job->hue != HUE_UNKNOWN && (entry->hue != job->hue || (!entry->w && job->size_w > 0))) {
            if ((entry->hue == HUE_UNKNOWN || !entry->w) && !entry->outside && g.cache_dir)
                hues_append(job->key, job->hue, job->size_w, job->size_h);
            entry->hue = job->hue;
            if (job->size_w > 0 && job->size_h > 0)
                entry->w = job->size_w, entry->h = job->size_h;
            g.learned = true;
            changed = true;
        }
        if (job->kind == JOB_LAYERS) {
            entry->layers_queued = false;
            if (job->pixels && job->front) {
                char back[64], front[64];
                layer_names(job->key, back, front, sizeof back);
                render_image_put(back, job->pixels, job->width, job->height);
                render_image_put(front, job->front, job->width, job->height);
                entry->layers_ready = true;
                entry->top = job->top;
                entry->layers_used = now_seconds();
                changed = true;
            }
        } else if (job->kind == JOB_THUMB) {
            entry->queued = false;
            if (job->pixels) {
                char name[64], soft[64];
                image_names(job->key, name, soft, sizeof name);
                render_image_put(name, job->pixels, job->width, job->height);
                if (job->soft)
                    render_image_put(soft, job->soft, job->soft_w, job->soft_h);
                entry->ready = true;
                entry->used = now_seconds();
                changed = true;
            } else if (job->error[0]) {
                fprintf(stderr, "callia-picker: %s\n", job->error);
            }
        } else if (job->kind == JOB_TILE) {
            entry->tile_queued = false;
            if (job->pixels) {
                char name[64];
                snprintf(name, sizeof name, "memory:wallpapers/%016llx/tile", (unsigned long long)job->key);
                render_image_put(name, job->pixels, job->width, job->height);
                entry->tile_ready = true;
                entry->tile_used = now_seconds();
                changed = true;
            } else if (job->error[0]) {
                fprintf(stderr, "callia-picker: %s\n", job->error);
            }
        }
    }
    jobs_free(done);
    evict();
    if (changed)
        services_changed(WATCH_GALLERY);
}

int gallery_fd(void)
{
    return g.pipe[0];
}

void gallery_start(void (*full_ready)(const char *, const char *, const char *, const char *, const char *))
{
    g.full_ready = full_ready;
    g.cache_dir = cache_dir();
    if (g.cache_dir)
        hues_load();
    worker_start();
}

void gallery_stop(void)
{
    if (g.started) {
        pthread_mutex_lock(&g.lock);
        g.quit = true;
        pthread_cond_signal(&g.wake);
        pthread_mutex_unlock(&g.lock);
        pthread_join(g.thread, NULL);
        close(g.pipe[0]);
        close(g.pipe[1]);
        g.started = false;
    }
    g.quit = false;
    for (size_t i = 0; i < sizeof softs / sizeof *softs; ++i) {
        free(softs[i].pixels);
        softs[i] = (struct soft){0};
    }
    jobs_free(g.urgent);
    jobs_free(g.thumbs);
    jobs_free(g.index);
    jobs_free(g.done);
    g.urgent = g.thumbs = g.index = g.done = NULL;
    entries_free();
    free(g.hues);
    g.hues = NULL;
    g.hue_count = g.hue_capacity = 0;
    free(g.cache_dir);
    g.cache_dir = NULL;
}

/* Decode the wallpaper itself; full_ready gets it. */
void gallery_decode(const char *path)
{
    worker_start();
    struct job *job = job_new(JOB_FULL, path, 0);
    if (!job)
        return;
    pthread_mutex_lock(&g.lock);
    queue_push(&g.urgent, job);
    pthread_cond_signal(&g.wake);
    pthread_mutex_unlock(&g.lock);
}

/* Lua */

static int gallery_list(lua_State *L)
{
    script_reads(L, WATCH_GALLERY);
    if (!g.scanned)
        scan();
    /* The same table until something in it is another: it's asked for several
       times a build, and there may be thousands. While they're indexed, what
       the worker learns is in it twice a second, and once it's done. */
    if (g.learned) {
        pthread_mutex_lock(&g.lock);
        bool more = g.index || g.thumbs || g.done;
        pthread_mutex_unlock(&g.lock);
        double now = now_seconds();
        if (!more || now - g.listed_at > 0.5) {
            g.learned = false;
            g.listed_at = now;
            ++g.listed;
        }
    }
    static const char list_key = 0;
    lua_rawgetp(L, LUA_REGISTRYINDEX, &list_key);
    if (lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 1);
        if (lua_tointeger(L, -1) == (lua_Integer)g.listed) {
            lua_rawgeti(L, -2, 2);
            return 1;
        }
    }
    lua_settop(L, 0);
    lua_createtable(L, (int)g.count, 0);
    lua_Integer listed = 0;
    for (size_t i = 0; i < g.count; ++i) {
        const struct entry *e = &g.entries[i];
        if (e->outside)
            continue;
        lua_createtable(L, 0, 4);
        lua_pushstring(L, e->path);
        lua_setfield(L, -2, "path");
        lua_pushstring(L, e->name);
        lua_setfield(L, -2, "name");
        if (e->hue >= 0) {
            lua_pushinteger(L, e->hue);
            lua_setfield(L, -2, "hue");
        }
        if (e->hue == HUE_NEUTRAL) {
            lua_pushboolean(L, 1);
            lua_setfield(L, -2, "neutral");
        }
        if (e->w > 0 && e->h > 0) {
            lua_pushinteger(L, e->w);
            lua_setfield(L, -2, "width");
            lua_pushinteger(L, e->h);
            lua_setfield(L, -2, "height");
        }
        lua_rawseti(L, -2, ++listed);
    }
    lua_createtable(L, 2, 0);
    lua_pushinteger(L, (lua_Integer)g.listed);
    lua_rawseti(L, -2, 1);
    lua_pushvalue(L, 1);
    lua_rawseti(L, -2, 2);
    lua_rawsetp(L, LUA_REGISTRYINDEX, &list_key);
    return 1;
}

/* An entry for a picture that isn't in the folders, until the next scan. */
static struct entry *outside_entry(const char *path)
{
    struct stat st;
    if (path[0] != '/' || g.count >= ENTRIES_MAX || stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return NULL;
    size_t capacity = g.count, before = g.count;
    struct entry *grown = realloc(g.entries, (g.count + 1) * sizeof *grown);
    if (!grown)
        return NULL;
    g.entries = grown;
    ++capacity;
    add_entry(path, &st, &capacity);
    if (g.count == before)
        return NULL;
    g.entries[before].outside = true;
    worker_start();
    return &g.entries[before];
}

/* thumbnail(path [, soft]): its image's name, or nil while it's made;
   thumbnail(path, "tile"): a small one, for a wall of them. Of a picture
   outside the folders too, which isn't kept in the cache. */
static int gallery_thumbnail(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    bool tile = lua_type(L, 2) == LUA_TSTRING && strcmp(lua_tostring(L, 2), "tile") == 0;
    bool soft = !tile && lua_toboolean(L, 2);
    script_reads(L, WATCH_GALLERY);
    if (!g.scanned)
        scan();
    struct entry *entry = find_path(path);
    if (!entry)
        entry = outside_entry(path);
    if (!entry)
        return 0;
    double now = now_seconds();
    if (tile ? entry->tile_ready : entry->ready) {
        char name[64], soft_name[64];
        image_names(entry->key, name, soft_name, sizeof name);
        if (tile) {
            entry->tile_used = now;
            snprintf(name, sizeof name, "memory:wallpapers/%016llx/tile", (unsigned long long)entry->key);
        } else {
            entry->used = now;
        }
        lua_pushstring(L, soft ? soft_name : name);
        return 1;
    }
    bool *queued = tile ? &entry->tile_queued : &entry->queued;
    if (tile)
        entry->tile_used = now;
    else
        entry->used = now;
    if (!*queued) {
        struct job *job = job_new(tile ? JOB_TILE : JOB_THUMB, entry->path, entry->key);
        if (job) {
            job->outside = entry->outside;
            *queued = true;
            pthread_mutex_lock(&g.lock);
            /* The newest asked first: it's what's on screen. */
            job->next = g.thumbs;
            g.thumbs = job;
            pthread_cond_signal(&g.wake);
            pthread_mutex_unlock(&g.lock);
        }
    }
    return 0;
}

/* layers(path): its images' names, what's behind (with what was in front
   filled in) and what's in front (clear around it), and where the front
   starts, down from the top as a fraction of the height; nil until they're
   made, or when detect.c hasn't seen it yet. */
static int gallery_layers(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    script_reads(L, WATCH_GALLERY);
    if (!g.scanned)
        scan();
    struct entry *entry = find_path(path);
    if (!entry)
        return 0;
    double now = now_seconds();
    entry->layers_used = now;
    if (entry->layers_ready) {
        char back[64], front[64];
        layer_names(entry->key, back, front, sizeof back);
        lua_pushstring(L, back);
        lua_pushstring(L, front);
        lua_pushnumber(L, entry->top);
        return 3;
    }
    if (entry->layers_queued || (entry->layers_asked > 0 && now - entry->layers_asked < 1.5))
        return 0;
    entry->layers_asked = now;
    if (!detected(entry->key))
        return 0;
    struct job *job = job_new(JOB_LAYERS, entry->path, entry->key);
    if (job) {
        entry->layers_queued = true;
        pthread_mutex_lock(&g.lock);
        job->next = g.thumbs;
        g.thumbs = job;
        pthread_cond_signal(&g.wake);
        pthread_mutex_unlock(&g.lock);
    }
    return 0;
}

/* An image's size from its header: a PNG's IHDR, a JPEG's first frame,
   a WebP's VP8, VP8L or VP8X chunk. False when it isn't one of them. */
static bool header_size(FILE *file, int *width, int *height)
{
    unsigned char h[32];
    size_t got = fread(h, 1, sizeof h, file);
    if (got >= 24 && memcmp(h, "\x89PNG\r\n\x1a\n", 8) == 0) {
        *width = h[16] << 24 | h[17] << 16 | h[18] << 8 | h[19];
        *height = h[20] << 24 | h[21] << 16 | h[22] << 8 | h[23];
        return true;
    }
    if (got >= 30 && memcmp(h, "RIFF", 4) == 0 && memcmp(h + 8, "WEBP", 4) == 0) {
        if (memcmp(h + 12, "VP8 ", 4) == 0) {
            *width = (h[26] | h[27] << 8) & 0x3fff;
            *height = (h[28] | h[29] << 8) & 0x3fff;
            return true;
        }
        if (memcmp(h + 12, "VP8L", 4) == 0) {
            uint32_t b = h[21] | h[22] << 8 | h[23] << 16 | (uint32_t)h[24] << 24;
            *width = (int)(b & 0x3fff) + 1;
            *height = (int)(b >> 14 & 0x3fff) + 1;
            return true;
        }
        if (memcmp(h + 12, "VP8X", 4) == 0) {
            *width = (h[24] | h[25] << 8 | h[26] << 16) + 1;
            *height = (h[27] | h[28] << 8 | h[29] << 16) + 1;
            return true;
        }
        return false;
    }
    if (got >= 4 && h[0] == 0xff && h[1] == 0xd8) {
        /* Marker by marker to the first start of frame. */
        if (fseek(file, 2, SEEK_SET) != 0)
            return false;
        for (int n = 0; n < 512; ++n) {
            int c = fgetc(file);
            while (c == 0xff)
                c = fgetc(file);
            if (c == EOF)
                return false;
            if (c == 0xd8 || c == 0x01 || (c >= 0xd0 && c <= 0xd7))
                continue;
            unsigned char m[7];
            if (fread(m, 1, 2, file) != 2)
                return false;
            int length = m[0] << 8 | m[1];
            if (c >= 0xc0 && c <= 0xcf && c != 0xc4 && c != 0xc8 && c != 0xcc) {
                if (fread(m, 1, 5, file) != 5)
                    return false;
                *height = m[1] << 8 | m[2];
                *width = m[3] << 8 | m[4];
                return true;
            }
            if (length < 2 || fseek(file, length - 2, SEEK_CUR) != 0)
                return false;
        }
    }
    return false;
}

/* info(path): { bytes, modified (seconds since 1970), width, height (the
   picture's own, from its header; not for SVGs) }, or nil when it can't be
   read. Read from the file each call: for one wallpaper, not a list. */
static int gallery_info(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    struct stat st;
    if (stat(path, &st) != 0)
        return 0;
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, (lua_Integer)st.st_size);
    lua_setfield(L, -2, "bytes");
    lua_pushinteger(L, (lua_Integer)st.st_mtime);
    lua_setfield(L, -2, "modified");
    FILE *file = fopen(path, "rb");
    int width = 0, height = 0;
    if (file && header_size(file, &width, &height) && width > 0 && height > 0) {
        lua_pushinteger(L, width);
        lua_setfield(L, -2, "width");
        lua_pushinteger(L, height);
        lua_setfield(L, -2, "height");
    }
    if (file)
        fclose(file);
    return 1;
}

/* picker.conf changed: the folders scanned again, if they were. */
void gallery_reload(void)
{
    if (!g.scanned)
        return;
    scan();
    services_changed(WATCH_GALLERY);
}

static int gallery_rescan(lua_State *L)
{
    (void)L;
    scan();
    services_changed(WATCH_GALLERY);
    return 0;
}

/* sample(x, y, width, height, output_width, output_height): the shown
   wallpaper under that box of an output it fills (cropped to cover it), as
   { color = "#rrggbb", luma = 0 to 1, busy = 0 to 1 (how much its lightness
   varies) }, from the small backdrop kept for the glass; nil before one. */
static int gallery_sample(lua_State *L)
{
    double x = luaL_checknumber(L, 1), y = luaL_checknumber(L, 2);
    double bw = luaL_checknumber(L, 3), bh = luaL_checknumber(L, 4);
    double ow = luaL_checknumber(L, 5), oh = luaL_checknumber(L, 6);
    script_reads(L, WATCH_WALLPAPER);
    const struct soft *soft = &softs[0];
    if (!soft->pixels || ow <= 0 || oh <= 0 || bw <= 0 || bh <= 0)
        return 0;
    /* The output's box in the backdrop's pixels: scaled to cover, centred. */
    double scale = fmax(ow / soft->width, oh / soft->height);
    double left = (soft->width - ow / scale) / 2, top = (soft->height - oh / scale) / 2;
    int x0 = (int)floor(left + x / scale), y0 = (int)floor(top + y / scale);
    int x1 = (int)ceil(left + (x + bw) / scale), y1 = (int)ceil(top + (y + bh) / scale);
    x0 = x0 < 0 ? 0 : x0 >= soft->width ? soft->width - 1 : x0;
    y0 = y0 < 0 ? 0 : y0 >= soft->height ? soft->height - 1 : y0;
    x1 = x1 <= x0 ? x0 + 1 : x1 > soft->width ? soft->width : x1;
    y1 = y1 <= y0 ? y0 + 1 : y1 > soft->height ? soft->height : y1;
    double r = 0, gr = 0, b = 0, l = 0, l2 = 0;
    int n = 0;
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            const unsigned char *p = soft->pixels + ((size_t)py * soft->width + px) * 4;
            double luma = (0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]) / 255;
            r += p[0];
            gr += p[1];
            b += p[2];
            l += luma;
            l2 += luma * luma;
            ++n;
        }
    }
    r /= n, gr /= n, b /= n, l /= n;
    double variance = l2 / n - l * l;
    char color[8];
    snprintf(color, sizeof color, "#%02x%02x%02x", (int)lround(r), (int)lround(gr), (int)lround(b));
    lua_createtable(L, 0, 3);
    lua_pushstring(L, color);
    lua_setfield(L, -2, "color");
    lua_pushnumber(L, l);
    lua_setfield(L, -2, "luma");
    lua_pushnumber(L, fmin(1, sqrt(variance > 0 ? variance : 0) * 4));
    lua_setfield(L, -2, "busy");
    return 1;
}

void gallery_lua(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"list", gallery_list}, {"thumbnail", gallery_thumbnail}, {"rescan", gallery_rescan},
        {"sample", gallery_sample}, {"info", gallery_info},     {"layers", gallery_layers},
        {NULL, NULL},
    };
    luaL_setfuncs(L, functions, 0);
    detect_lua(L);
}
