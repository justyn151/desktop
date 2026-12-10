/* fs: the filesystem for apps, loaded by require "fs" and only in an app's
   process (the shell never loads it). Folders are read on a worker thread
   and kept, a few at a time, with an inotify watch each: a change reads the
   folder again there, and the bindings that read it build again. The
   listing and natural order come from files.c, with their checks.

     fs.generation(path)   a number that changes when the folder does, or
                           nil while it's first read (it's asked for then)
     fs.list(path)         { path, error, generation, entries = { ... } },
                           or nil while it's read; entries sorted folders
                           first, then naturally by name: each { name, dir,
                           link, broken, hidden, exec, size, mtime, mode }
     fs.less(a, b)         natural order of two names: "file2" < "file10"
     fs.open(path)         the file in its default application (or the
                           first that takes its type); true, or nil and why
     fs.mime(path)         its MIME type
     fs.home()             $HOME
     fs.parent(path)       the folder it's in, "/" for "/"
     fs.normal(path)       ~ expanded, . and .. and doubled slashes gone */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <lauxlib.h>
#include <lua.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#define KEPT 16          /* Folders kept read and watched; the least used go first. */
#define SETTLE 0.08      /* After a change, wait this long for more before reading again. */
#define WATCH_MASK (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB | \
                    IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR)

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

struct job {
    struct job *next;
    char *path;
    struct listing listing;
};

static struct {
    struct folder folders[KEPT];
    int inotify;
    int done_fd; /* eventfd: the worker finished a job. */
    pthread_t thread;
    bool started, stopping;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    struct job *todo, *done;
    DeskApps apps;
    bool apps_loaded;
    bool synchronous; /* --snapshot: read in place, there's no loop. */
} fs = {.inotify = -1, .done_fd = -1, .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER};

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

/* The worker */

static void *worker(void *unused)
{
    (void)unused;
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);
    pthread_mutex_lock(&fs.lock);
    for (;;) {
        while (!fs.todo && !fs.stopping)
            pthread_cond_wait(&fs.wake, &fs.lock);
        if (fs.stopping)
            break;
        struct job *job = fs.todo;
        fs.todo = job->next;
        pthread_mutex_unlock(&fs.lock);
        listing_read(&job->listing, job->path);
        pthread_mutex_lock(&fs.lock);
        job->next = fs.done;
        fs.done = job;
        uint64_t one = 1;
        if (write(fs.done_fd, &one, sizeof one) < 0) {
            /* The counter is full: the loop is waking already. */
        }
    }
    pthread_mutex_unlock(&fs.lock);
    return NULL;
}

static bool start(void)
{
    if (fs.started)
        return true;
    fs.done_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    fs.inotify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (fs.done_fd < 0)
        return false;
    for (size_t i = 0; i < KEPT; ++i)
        fs.folders[i].wd = -1;
    if (pthread_create(&fs.thread, NULL, worker, NULL) != 0) {
        close(fs.done_fd);
        fs.done_fd = -1;
        return false;
    }
    fs.started = true;
    return true;
}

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
    struct job *job = calloc(1, sizeof *job);
    if (!job || !(job->path = strdup(folder->path))) {
        free(job);
        return;
    }
    folder->queued = true;
    folder->again = false;
    folder->due = 0;
    pthread_mutex_lock(&fs.lock);
    /* The newest first: it's what the window waits for. */
    job->next = fs.todo;
    fs.todo = job;
    pthread_cond_signal(&fs.wake);
    pthread_mutex_unlock(&fs.lock);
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
    /* One still being read is skipped over only when it's the only choice:
       its result finds no folder and is dropped. */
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

/* The loop */

void fs_pollfds(struct pollfd *fds)
{
    fds[0] = (struct pollfd){fs.started ? fs.done_fd : -1, POLLIN, 0};
    fds[1] = (struct pollfd){fs.started ? fs.inotify : -1, POLLIN, 0};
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

void fs_dispatch(const struct pollfd *fds, double now)
{
    if (!fs.started)
        return;
    bool changed = false;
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
            /* Nothing to read: woken by the other. */
        }
        pthread_mutex_lock(&fs.lock);
        struct job *done = fs.done;
        fs.done = NULL;
        pthread_mutex_unlock(&fs.lock);
        while (done) {
            struct job *job = done;
            done = job->next;
            struct folder *folder = folder_find(job->path);
            if (folder && folder->queued) {
                folder->queued = false;
                listing_free(&folder->listing);
                folder->listing = job->listing;
                job->listing = (struct listing){0};
                folder->generation++;
                if (!folder->generation)
                    folder->generation = 1;
                /* A folder made again after it went: watch the new one. */
                if (folder->wd < 0 && fs.inotify >= 0 && !folder->listing.error)
                    folder->wd = inotify_add_watch(fs.inotify, folder->path, WATCH_MASK);
                if (folder->again)
                    queue_read(folder);
                changed = true;
            }
            listing_free(&job->listing);
            free(job->path);
            free(job);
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
    if (!fs.started)
        return;
    pthread_mutex_lock(&fs.lock);
    fs.stopping = true;
    pthread_cond_signal(&fs.wake);
    pthread_mutex_unlock(&fs.lock);
    pthread_join(fs.thread, NULL);
    for (size_t i = 0; i < KEPT; ++i)
        folder_drop(&fs.folders[i]);
    for (struct job *lists[] = {fs.todo, fs.done}, **list = lists; list < lists + 2; ++list) {
        while (*list) {
            struct job *job = *list;
            *list = job->next;
            listing_free(&job->listing);
            free(job->path);
            free(job);
        }
    }
    fs.todo = fs.done = NULL;
    if (fs.inotify >= 0)
        close(fs.inotify);
    close(fs.done_fd);
    fs.inotify = fs.done_fd = -1;
    if (fs.apps_loaded)
        desk_apps_free(&fs.apps);
    fs.apps_loaded = false;
    fs.started = fs.stopping = false;
}

/* Paths */

/* path with ~ expanded, . and .. resolved by name and slashes single, into
   out; false when it doesn't fit or isn't absolute. */
static bool normalize(const char *path, char *out, size_t size)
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

static const char *check_path(lua_State *L, int index, char *out, size_t size)
{
    const char *path = luaL_checkstring(L, index);
    if (!normalize(path, out, size))
        luaL_argerror(L, index, "not an absolute path");
    return out;
}

/* Lua */

static int lua_generation(lua_State *L)
{
    char path[PATH_MAX];
    check_path(L, 1, path, sizeof path);
    script_reads(L, WATCH_FILES);
    struct folder *folder = folder_get(path);
    if (!folder || !folder->generation)
        return 0;
    lua_pushinteger(L, folder->generation);
    return 1;
}

static void set_string(lua_State *L, const char *key, const char *value)
{
    lua_pushstring(L, value);
    lua_setfield(L, -2, key);
}

static void set_boolean(lua_State *L, const char *key, bool value)
{
    if (!value)
        return; /* Left out: nil is false, and the tables stay small. */
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, key);
}

static int lua_list(lua_State *L)
{
    char path[PATH_MAX];
    check_path(L, 1, path, sizeof path);
    script_reads(L, WATCH_FILES);
    struct folder *folder = folder_get(path);
    if (!folder || !folder->generation)
        return 0;
    const struct listing *listing = &folder->listing;
    lua_createtable(L, 0, 4);
    set_string(L, "path", folder->path);
    if (listing->error)
        set_string(L, "error", strerror(listing->error));
    lua_pushinteger(L, folder->generation);
    lua_setfield(L, -2, "generation");
    lua_createtable(L, (int)listing->count, 0);
    for (size_t i = 0; i < listing->count; ++i) {
        const struct entry *e = &listing->entries[i];
        lua_createtable(L, 0, 6);
        set_string(L, "name", e->name);
        lua_pushinteger(L, e->size);
        lua_setfield(L, -2, "size");
        lua_pushnumber(L, e->mtime);
        lua_setfield(L, -2, "mtime");
        lua_pushinteger(L, e->mode);
        lua_setfield(L, -2, "mode");
        set_boolean(L, "dir", e->dir);
        set_boolean(L, "link", e->link);
        set_boolean(L, "broken", e->broken);
        set_boolean(L, "hidden", e->hidden);
        set_boolean(L, "exec", e->exec);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    lua_setfield(L, -2, "entries");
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
    check_path(L, 1, path, sizeof path);
    lua_pushstring(L, mime_of(path));
    return 1;
}

static int lua_open(lua_State *L)
{
    char path[PATH_MAX];
    check_path(L, 1, path, sizeof path);
    script_no_binding(L, "fs.open");
    const char *mime = mime_of(path);
    const DeskApp *app = NULL;
    if (fs.apps_loaded)
        desk_apps_for(&fs.apps, mime, &app, 1);
    if (!app) {
        lua_pushnil(L);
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

static int lua_home(lua_State *L)
{
    const char *home = getenv("HOME");
    lua_pushstring(L, home && home[0] == '/' ? home : "/");
    return 1;
}

static int lua_parent(lua_State *L)
{
    char path[PATH_MAX];
    check_path(L, 1, path, sizeof path);
    char *slash = strrchr(path, '/');
    if (slash)
        slash[slash == path] = '\0';
    lua_pushstring(L, path);
    return 1;
}

static int lua_normal(lua_State *L)
{
    char path[PATH_MAX];
    if (!normalize(luaL_checkstring(L, 1), path, sizeof path))
        return 0;
    lua_pushstring(L, path);
    return 1;
}

static int fs_open(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"generation", lua_generation}, {"list", lua_list}, {"less", lua_less}, {"open", lua_open},
        {"mime", lua_mime}, {"home", lua_home}, {"parent", lua_parent}, {"normal", lua_normal},
        {NULL, NULL},
    };
    luaL_newlib(L, functions);
    return 1;
}

/* Read folders in place, without the worker: for --snapshot. */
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
