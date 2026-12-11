/* fs's half that changes things: copying, moving and deleting for good on
   a thread of their own, one job at a time with the rest queued behind it,
   and what's quick enough to do in place (renaming, the trash, taking back
   a new file). From files.c's jobs, with its rules:

   - nothing is replaced without asking: a name that's taken holds the job
     with a question (skip, keep both, replace or merge), for this one or
     for all, until fs.answer
   - a copy is written to a hidden file beside its target and renamed into
     place when whole, so cancelling or failing never leaves half a file
   - recursive work never follows a link (it's copied as a link) and never
     goes into another mounted file system
   - only what's really inside home (links resolved), the trash and the
     folders files.conf's [safety] writable names may change, unless it
     runs as root, so a slip can't delete the system

     fs.copy(paths, folder)    a job: id, or nil and why
     fs.move(paths, folder)
     fs.delete(paths)          for good; from the trash, their info goes too
     fs.empty_trash()
     fs.jobs()                 those not finished, the running one first:
                               { id, kind, count, name, destination, current,
                               bytes, total_bytes, items, total_items,
                               counted, running, paused, asking = { target,
                               source, folders, several } }
     fs.pause(id, paused)      fs.cancel(id)
     fs.answer(id, "skip" | "both" | "replace" | "cancel" [, all])
     fs.finished()             a number that grows as jobs finish, for
                               callia.on_change
     fs.take_finished()        the finished jobs since the last call: { id,
                               kind, destination, made = { { from, to } },
                               failed, why, skipped, merged, cancelled }
     fs.trash(paths)           moved = { { from, to } }, failed = { { path,
                               why, code } } (code "protected", "drive")
     fs.restore(paths)         from the trash to where each came from: the
                               same two lists
     fs.trash_folder()         the trash's files/, where it's browsed
     fs.origin(path)           where a thing in the trash came from
     fs.rename(from, to)       never over something: true, or nil, why and
                               code ("exists", "drive", "protected")
     fs.unmake(path)           an empty folder or file made by mistake goes:
                               true, or nil, why and code ("not_empty")
     fs.writable(folder)       whether what's in it may change */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"
#include "modules/fs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <lauxlib.h>
#include <limits.h>
#include <lua.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum kind { COPY, MOVE, DELETE };
enum answer { ANSWER_NONE, ANSWER_SKIP, ANSWER_BOTH, ANSWER_REPLACE, ANSWER_CANCEL };

struct job {
    int id;
    enum kind kind;
    char **sources;
    size_t count;
    char *destination;              /* Copy and move: the folder they go into. */
    char *trash_dir;                /* Delete from the trash: its info files go too. */
    _Atomic long long bytes_done, bytes_total;
    _Atomic long items_done, items_total;
    _Atomic bool cancel, paused;
    bool counted, running;          /* Under the lock. */
    char current[256];              /* The name being worked on. Under the lock. */
    /* A question: target is taken. Under the lock. */
    bool asking;
    char *ask_source, *ask_target;
    bool ask_directories;           /* Both are folders: merge instead of replace. */
    enum answer answer, answer_all;
    /* Results. */
    int error;
    char *error_name;
    size_t failed, skipped, merged;
    char **made_from, **made;       /* Each top-level item done: where it was and where it is. */
    size_t made_count;
};

static struct {
    pthread_t thread;
    bool started;
    _Atomic bool quit;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    int event;                      /* eventfd: progress, a question or a job done. */
    struct job **queue;             /* Not finished, in order. */
    size_t queue_count;
    struct job **finished;
    size_t finished_count;
    int next_id;
    long long finished_serial;
    uint64_t signalled_ms;
    /* Protection. */
    bool known, root;
    char *home_real, *trash_dir, *trash_files, *trash_real;
    char **writable;
    size_t writable_count;
} t = {.event = -1, .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER};

/* Paths */

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash && slash[1] ? slash + 1 : path;
}

static char *parent_path(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash)
        return strdup(".");
    if (slash == path)
        return strdup("/");
    return strndup(path, (size_t)(slash - path));
}

static char *join_path(const char *directory, const char *name)
{
    char *path = NULL;
    if (asprintf(&path, "%s%s%s", directory, strcmp(directory, "/") == 0 ? "" : "/", name) < 0)
        return NULL;
    return path;
}

static void free_paths(char **paths, size_t count)
{
    for (size_t i = 0; paths && i < count; ++i)
        free(paths[i]);
    free(paths);
}

static uint64_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

/* Protection */

static void config_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)data;
    (void)line;
    if (!key || strcmp(section, "safety") != 0 || strcmp(key, "writable") != 0)
        return;
    free_paths(t.writable, t.writable_count);
    t.writable = NULL;
    t.writable_count = 0;
    char *list = strdup(value), *save = NULL;
    for (char *part = list ? strtok_r(list, ":", &save) : NULL; part; part = strtok_r(NULL, ":", &save)) {
        char *expanded = desk_expand_home(part), *real = expanded ? realpath(expanded, NULL) : NULL;
        free(expanded);
        char **grown = real ? realloc(t.writable, (t.writable_count + 1) * sizeof *grown) : NULL;
        if (!grown) {
            free(real);
            continue;
        }
        t.writable = grown;
        t.writable[t.writable_count++] = real;
    }
    free(list);
}

/* Home, the trash and the config's writable folders, found once. */
static void know(void)
{
    if (t.known)
        return;
    t.known = true;
    t.root = geteuid() == 0;
    const char *home = getenv("HOME");
    t.home_real = home && home[0] == '/' ? realpath(home, NULL) : NULL;
    const char *data = getenv("XDG_DATA_HOME");
    if (data && data[0] == '/') {
        if (asprintf(&t.trash_dir, "%s/Trash", data) < 0)
            t.trash_dir = NULL;
    } else if (home && home[0] == '/' && asprintf(&t.trash_dir, "%s/.local/share/Trash", home) < 0) {
        t.trash_dir = NULL;
    }
    if (t.trash_dir) {
        t.trash_files = join_path(t.trash_dir, "files");
        char *info = join_path(t.trash_dir, "info");
        if (t.trash_files && info) {
            fs_make_private_directories(info);
            char *files = strdup(t.trash_files);
            if (files)
                fs_make_private_directories(files);
            free(files);
        }
        free(info);
        t.trash_real = realpath(t.trash_dir, NULL);
    }
    char *config = desk_config_path("files");
    if (config)
        desk_ini_load(config, config_line, NULL);
    free(config);
}

static bool under(const char *path, const char *root)
{
    size_t length = strlen(root);
    return strncmp(path, root, length) == 0 && (path[length] == '/' || path[length] == 0 || strcmp(root, "/") == 0);
}

bool fs_may_modify(const char *directory)
{
    know();
    if (t.root)
        return true;
    if (!t.home_real || strcmp(t.home_real, "/") == 0)
        return false;
    char *real = realpath(directory, NULL);
    if (!real)
        return false;
    bool inside = under(real, t.home_real) || (t.trash_real && under(real, t.trash_real));
    for (size_t i = 0; !inside && i < t.writable_count; ++i)
        inside = under(real, t.writable[i]);
    free(real);
    return inside;
}

static bool parent_may_change(const char *path)
{
    char *parent = parent_path(path);
    bool allowed = parent && fs_may_modify(parent);
    free(parent);
    return allowed;
}

static void protected_message(const char *directory, char *out, size_t size)
{
    const char *home = getenv("HOME");
    size_t length = home ? strlen(home) : 0;
    bool in_home = length && strncmp(directory, home, length) == 0 && (directory[length] == '/' || !directory[length]);
    snprintf(out, size, "%s%s is protected: files only changes things inside your home directory",
             in_home ? "~" : "", in_home ? directory + length : directory);
}

void fs_push_protected(lua_State *L, const char *directory)
{
    char message[PATH_MAX + 100];
    protected_message(directory, message, sizeof message);
    lua_pushstring(L, message);
}

/* rename, refusing to replace anything. */
static int move_no_replace(const char *from, const char *to)
{
    if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0)
        return 0;
    if (errno != EINVAL && errno != ENOSYS)
        return errno;
    struct stat info;
    if (lstat(to, &info) == 0)
        return EEXIST;
    return rename(from, to) == 0 ? 0 : errno;
}

/* The trash, as the freedesktop spec has it */

static char *trash_info_path(const char *trash_dir, const char *name)
{
    char *path = NULL;
    if (asprintf(&path, "%s/info/%s.trashinfo", trash_dir, name) < 0)
        return NULL;
    return path;
}

/* An info file with where it came from and when, then the thing itself,
   under a name not yet used there. */
static int trash_one(const char *path, char **trashed)
{
    *trashed = NULL;
    know();
    if (!t.trash_files)
        return ENOENT;
    struct stat item, trash;
    if (lstat(path, &item) != 0)
        return errno;
    if (stat(t.trash_files, &trash) != 0)
        return errno;
    if (item.st_dev != trash.st_dev)
        return EXDEV; /* Only the home trash, on home's drive, for now. */
    char *uri = fs_path_uri(path);
    if (!uri)
        return ENOMEM;
    char date[32];
    time_t now = time(NULL);
    strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", localtime(&now));
    const char *name = base_name(path), *dot = strrchr(name, '.');
    size_t stem = dot && dot != name ? (size_t)(dot - name) : strlen(name);
    int error = EEXIST;
    for (int n = 1; n < 10000 && error == EEXIST; ++n) {
        char *candidate = NULL;
        if (n == 1 ? asprintf(&candidate, "%s", name) < 0
                   : asprintf(&candidate, "%.*s.%d%s", (int)stem, name, n, name + stem) < 0) {
            error = ENOMEM;
            break;
        }
        char *info = trash_info_path(t.trash_dir, candidate), *target = join_path(t.trash_files, candidate);
        free(candidate);
        int fd = info && target ? open(info, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600) : -1;
        struct stat taken;
        if (fd < 0) {
            error = info && target ? errno : ENOMEM;
        } else if (lstat(target, &taken) == 0) {
            close(fd);
            unlink(info);
            error = EEXIST;
        } else {
            dprintf(fd, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", uri + strlen("file://"), date);
            error = close(fd) == 0 ? 0 : errno;
            if (!error && rename(path, target) != 0)
                error = errno;
            if (error)
                unlink(info);
            else
                *trashed = target, target = NULL;
        }
        free(info);
        free(target);
    }
    free(uri);
    return error;
}

static int hex(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Where an item in the trash came from, from its info file. */
static char *trash_origin(const char *name)
{
    know();
    char *info = t.trash_dir ? trash_info_path(t.trash_dir, name) : NULL;
    FILE *file = info ? fopen(info, "re") : NULL;
    free(info);
    if (!file)
        return NULL;
    char *line = NULL, *origin = NULL;
    size_t capacity = 0;
    ssize_t length;
    while (!origin && (length = getline(&line, &capacity, file)) > 0) {
        while (length && (line[length - 1] == '\n' || line[length - 1] == '\r'))
            line[--length] = 0;
        if (strncmp(line, "Path=", 5) != 0 || line[5] != '/')
            continue;
        origin = malloc((size_t)length);
        char *out = origin;
        for (const char *at = line + 5; out && *at; ++at) {
            if (at[0] == '%' && hex(at[1]) >= 0 && hex(at[2]) >= 0) {
                *out++ = (char)(hex(at[1]) * 16 + hex(at[2]));
                at += 2;
            } else {
                *out++ = *at;
            }
        }
        if (out)
            *out = 0;
        if (origin && (strlen(origin) != (size_t)(out - origin) || origin[0] != '/')) {
            free(origin); /* A NUL in it, or not a path. */
            origin = NULL;
        }
    }
    free(line);
    fclose(file);
    return origin;
}

/* Jobs, on the worker */

static void job_free(struct job *job)
{
    if (!job)
        return;
    free_paths(job->sources, job->count);
    free_paths(job->made_from, job->made_count);
    free_paths(job->made, job->made_count);
    free(job->destination);
    free(job->trash_dir);
    free(job->ask_source);
    free(job->ask_target);
    free(job->error_name);
    free(job);
}

/* Tell the loop, at most ten times a second unless it matters. Under the lock. */
static void worker_signal(bool now)
{
    uint64_t time = now_ms();
    if (!now && time - t.signalled_ms < 100)
        return;
    t.signalled_ms = time;
    uint64_t one = 1;
    (void)!write(t.event, &one, sizeof one);
}

static void job_status(struct job *job, const char *name)
{
    pthread_mutex_lock(&t.lock);
    snprintf(job->current, sizeof job->current, "%s", name);
    worker_signal(false);
    pthread_mutex_unlock(&t.lock);
}

static void job_failed(struct job *job, int error, const char *name)
{
    if (error == ECANCELED)
        return;
    ++job->failed;
    if (!job->error) {
        job->error = error;
        job->error_name = strdup(name);
    }
}

/* Whether to stop; a paused job waits here until it's resumed. */
static bool cancelled(struct job *job)
{
    if (atomic_load(&job->paused)) {
        pthread_mutex_lock(&t.lock);
        while (atomic_load(&job->paused) && !atomic_load(&job->cancel) && !t.quit)
            pthread_cond_wait(&t.wake, &t.lock);
        pthread_mutex_unlock(&t.lock);
    }
    return atomic_load(&job->cancel) || t.quit;
}

/* Count what's under name, as the job will go through it. */
static void job_count(struct job *job, int directory, const char *name, dev_t device)
{
    struct stat info;
    if (cancelled(job) || fstatat(directory, name, &info, AT_SYMLINK_NOFOLLOW) != 0)
        return;
    atomic_fetch_add(&job->items_total, 1);
    if (S_ISREG(info.st_mode) && job->kind != DELETE)
        atomic_fetch_add(&job->bytes_total, (long long)info.st_size);
    if (!S_ISDIR(info.st_mode) || info.st_dev != device)
        return;
    int fd = openat(directory, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    DIR *dir = fd >= 0 ? fdopendir(fd) : NULL;
    if (!dir) {
        if (fd >= 0)
            close(fd);
        return;
    }
    struct dirent *item;
    while ((item = readdir(dir))) {
        if (strcmp(item->d_name, ".") != 0 && strcmp(item->d_name, "..") != 0)
            job_count(job, dirfd(dir), item->d_name, device);
    }
    closedir(dir);
}

/* Remove name in directory and everything under it, never following a
   link and never leaving its file system, like rm -r --one-file-system. */
static int remove_at(struct job *job, int directory, const char *name, dev_t device)
{
    if (job && cancelled(job))
        return ECANCELED;
    struct stat info;
    if (fstatat(directory, name, &info, AT_SYMLINK_NOFOLLOW) != 0)
        return errno == ENOENT ? 0 : errno;
    if (job)
        atomic_fetch_add(&job->items_done, 1);
    if (!S_ISDIR(info.st_mode))
        return unlinkat(directory, name, 0) == 0 ? 0 : errno;
    if (info.st_dev != device)
        return EXDEV; /* A mount point: what's mounted there stays. */
    int fd = openat(directory, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return errno;
    DIR *dir = fdopendir(fd);
    if (!dir) {
        int error = errno;
        close(fd);
        return error;
    }
    int first = 0;
    struct dirent *item;
    while ((item = readdir(dir))) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0)
            continue;
        int error = remove_at(job, fd, item->d_name, device);
        if (error && !first)
            first = error;
    }
    closedir(dir);
    if (!first && unlinkat(directory, name, AT_REMOVEDIR) != 0)
        first = errno;
    return first;
}

static int remove_path(struct job *job, const char *path)
{
    char *parent = parent_path(path);
    int fd = parent ? open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
    free(parent);
    if (fd < 0)
        return errno;
    struct stat info;
    int error = fstatat(fd, base_name(path), &info, AT_SYMLINK_NOFOLLOW) == 0
                    ? remove_at(job, fd, base_name(path), info.st_dev)
                    : errno;
    close(fd);
    return error;
}

/* "name (2).ext" and so on: the first not taken in directory. */
static char *unused_name(const char *directory, const char *name)
{
    const char *dot = strrchr(name, '.');
    size_t stem = dot && dot != name ? (size_t)(dot - name) : strlen(name);
    for (int n = 2; n < 10000; ++n) {
        char *candidate = NULL, *path;
        if (asprintf(&candidate, "%.*s (%d)%s", (int)stem, name, n, name + stem) < 0)
            return NULL;
        path = join_path(directory, candidate);
        free(candidate);
        struct stat info;
        if (!path || lstat(path, &info) != 0)
            return path;
        free(path);
    }
    return NULL;
}

/* Ask what to do about target, taken; wait for fs.answer. */
static enum answer job_ask(struct job *job, const char *source, const char *target, bool directories)
{
    pthread_mutex_lock(&t.lock);
    if (job->answer_all != ANSWER_NONE) {
        enum answer all = job->answer_all;
        pthread_mutex_unlock(&t.lock);
        return all;
    }
    free(job->ask_source);
    free(job->ask_target);
    job->ask_source = strdup(source);
    job->ask_target = strdup(target);
    job->ask_directories = directories;
    job->answer = ANSWER_NONE;
    job->asking = true;
    worker_signal(true);
    while (job->answer == ANSWER_NONE && !atomic_load(&job->cancel) && !t.quit)
        pthread_cond_wait(&t.wake, &t.lock);
    enum answer answer = atomic_load(&job->cancel) || t.quit ? ANSWER_CANCEL : job->answer;
    job->asking = false;
    worker_signal(true);
    pthread_mutex_unlock(&t.lock);
    return answer;
}

/* Where source goes in directory: *target, or NULL to skip it. */
static int resolve(struct job *job, const char *source, bool source_directory, const char *directory, char **target,
                   bool *merge, bool *replace)
{
    *merge = *replace = false;
    *target = join_path(directory, base_name(source));
    if (!*target)
        return ENOMEM;
    struct stat there;
    if (lstat(*target, &there) != 0)
        return 0;
    if (strcmp(*target, source) == 0) {
        free(*target);
        *target = NULL;
        if (job->kind == MOVE)
            return 0; /* Already there. */
        *target = unused_name(directory, base_name(source)); /* A copy beside it. */
        return *target ? 0 : ENOMEM;
    }
    bool directories = source_directory && S_ISDIR(there.st_mode);
    switch (job_ask(job, source, *target, directories)) {
    case ANSWER_SKIP:
        ++job->skipped;
        free(*target);
        *target = NULL;
        return 0;
    case ANSWER_BOTH:
        free(*target);
        *target = unused_name(directory, base_name(source));
        return *target ? 0 : ENOMEM;
    case ANSWER_REPLACE:
        *merge = directories;
        *replace = !directories;
        return 0;
    default:
        free(*target);
        *target = NULL;
        return ECANCELED;
    }
}

/* A regular file's bytes, mode and times to a hidden file beside target,
   renamed into place when whole. */
static int copy_file(struct job *job, const char *source, const struct stat *info, const char *target, bool replace)
{
    job_status(job, base_name(source));
    int in = open(source, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (in < 0)
        return errno;
    char *directory = parent_path(target), *partial = NULL;
    if (!directory || asprintf(&partial, "%s/.%s.files-partial-%ld", directory, base_name(target), (long)getpid()) < 0) {
        free(directory);
        close(in);
        return ENOMEM;
    }
    free(directory);
    int out = open(partial, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    int error = out < 0 ? errno : 0;
    bool plain = false;
    char *buffer = NULL;
    while (!error) {
        if (cancelled(job)) {
            error = ECANCELED;
            break;
        }
        ssize_t moved;
        if (!plain) {
            moved = copy_file_range(in, NULL, out, NULL, 4 << 20, 0);
            if (moved < 0 && (errno == EXDEV || errno == EINVAL || errno == ENOSYS || errno == EOPNOTSUPP)) {
                plain = true;
                continue;
            }
        } else {
            if (!buffer && !(buffer = malloc(1 << 20))) {
                error = ENOMEM;
                break;
            }
            moved = read(in, buffer, 1 << 20);
            for (ssize_t written = 0; moved > 0 && written < moved;) {
                ssize_t step = write(out, buffer + written, (size_t)(moved - written));
                if (step < 0) {
                    if (errno == EINTR)
                        continue;
                    moved = -1;
                    break;
                }
                written += step;
            }
        }
        if (moved < 0) {
            if (errno == EINTR)
                continue;
            error = errno;
        } else if (moved == 0) {
            break;
        } else {
            atomic_fetch_add(&job->bytes_done, (long long)moved);
            pthread_mutex_lock(&t.lock);
            worker_signal(false);
            pthread_mutex_unlock(&t.lock);
        }
    }
    free(buffer);
    close(in);
    if (!error) {
        struct timespec times[2] = {info->st_atim, info->st_mtim};
        fchmod(out, info->st_mode & 07777);
        futimens(out, times);
    }
    if (out >= 0 && close(out) != 0 && !error)
        error = errno;
    if (!error)
        error = replace ? (rename(partial, target) == 0 ? 0 : errno) : move_no_replace(partial, target);
    if (error && out >= 0)
        unlink(partial);
    free(partial);
    return error;
}

/* source to target, the whole tree. merge: target is a folder already. */
static int copy_tree(struct job *job, const char *source, const struct stat *info, const char *target, bool merge,
                     bool replace, dev_t device)
{
    if (cancelled(job))
        return ECANCELED;
    atomic_fetch_add(&job->items_done, 1);
    if (replace) {
        /* A file over a file is renamed over it when whole; anything else
           takes the old one's place once it's gone. */
        struct stat there;
        if (lstat(target, &there) == 0 && (S_ISDIR(there.st_mode) || !S_ISREG(info->st_mode))) {
            int error = remove_path(NULL, target);
            if (error)
                return error;
            replace = false;
        }
    }
    if (S_ISREG(info->st_mode))
        return copy_file(job, source, info, target, replace);
    if (S_ISLNK(info->st_mode)) {
        char link[PATH_MAX];
        ssize_t length = readlink(source, link, sizeof link - 1);
        if (length < 0)
            return errno;
        link[length] = 0;
        return symlink(link, target) == 0 ? 0 : errno;
    }
    if (!S_ISDIR(info->st_mode))
        return ENOTSUP; /* Devices, pipes, sockets. */
    job_status(job, base_name(source));
    if (!merge && mkdir(target, (info->st_mode & 07777) | 0700) != 0)
        return errno;
    if (info->st_dev != device)
        return 0; /* A mount point: its folder, not what's mounted. */
    DIR *dir = opendir(source);
    if (!dir)
        return errno;
    int first = 0;
    struct dirent *item;
    while ((item = readdir(dir))) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0)
            continue;
        char *child = join_path(source, item->d_name);
        struct stat child_info;
        int error = child && lstat(child, &child_info) == 0 ? 0 : errno ? errno : ENOMEM;
        char *child_target = NULL;
        bool child_merge = false, child_replace = false;
        if (!error && merge)
            error = resolve(job, child, S_ISDIR(child_info.st_mode), target, &child_target, &child_merge, &child_replace);
        else if (!error)
            child_target = join_path(target, item->d_name);
        if (!error && child_target)
            error = copy_tree(job, child, &child_info, child_target, child_merge, child_replace, device);
        free(child);
        free(child_target);
        if (error == ECANCELED) {
            first = ECANCELED;
            break;
        }
        if (error > 0)
            job_failed(job, error, item->d_name);
        if (error && !first)
            first = error;
    }
    closedir(dir);
    if (!merge) {
        struct timespec times[2] = {info->st_atim, info->st_mtim};
        chmod(target, info->st_mode & 07777);
        utimensat(AT_FDCWD, target, times, AT_SYMLINK_NOFOLLOW);
    }
    return first == ECANCELED ? ECANCELED : first ? -1 : 0; /* -1: already counted. */
}

/* A rename on the same file system (merging a folder into one there by
   moving what's inside), else a copy and then the original goes. */
static int move_tree(struct job *job, const char *source, const struct stat *info, const char *target, bool merge,
                     bool replace)
{
    if (cancelled(job))
        return ECANCELED;
    job_status(job, base_name(source));
    if (!merge) {
        int error = replace ? (rename(source, target) == 0 ? 0 : errno) : move_no_replace(source, target);
        if (error == EISDIR || error == ENOTDIR || error == ENOTEMPTY || error == EEXIST) {
            if (replace && (error = remove_path(NULL, target)) == 0)
                error = move_no_replace(source, target);
        }
        if (error != EXDEV) {
            if (!error)
                atomic_fetch_add(&job->items_done, 1);
            return error;
        }
        error = copy_tree(job, source, info, target, false, replace, info->st_dev);
        return error ? error : remove_path(NULL, source);
    }
    DIR *dir = opendir(source);
    if (!dir)
        return errno;
    int first = 0;
    struct dirent *item;
    while ((item = readdir(dir))) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0)
            continue;
        char *child = join_path(source, item->d_name), *child_target = NULL;
        struct stat child_info;
        bool child_merge, child_replace;
        int error = child && lstat(child, &child_info) == 0 ? 0 : errno ? errno : ENOMEM;
        if (!error)
            error = resolve(job, child, S_ISDIR(child_info.st_mode), target, &child_target, &child_merge, &child_replace);
        if (!error && child_target)
            error = move_tree(job, child, &child_info, child_target, child_merge, child_replace);
        free(child);
        free(child_target);
        if (error == ECANCELED) {
            first = ECANCELED;
            break;
        }
        if (error > 0) {
            job_failed(job, error, item->d_name);
            first = first ? first : -1;
        }
    }
    closedir(dir);
    if (!first)
        rmdir(source); /* Skipped things keep it. */
    atomic_fetch_add(&job->items_done, 1);
    return first;
}

static void job_made(struct job *job, const char *from, const char *to)
{
    char **froms = realloc(job->made_from, (job->made_count + 1) * sizeof *froms);
    if (froms)
        job->made_from = froms;
    char **tos = realloc(job->made, (job->made_count + 1) * sizeof *tos);
    if (tos)
        job->made = tos;
    if (!froms || !tos)
        return;
    job->made_from[job->made_count] = strdup(from);
    job->made[job->made_count++] = strdup(to);
}

static void job_run(struct job *job)
{
    /* Count first, for the bar; a move within a file system is a rename a piece. */
    struct stat destination;
    bool have_destination = job->destination && stat(job->destination, &destination) == 0;
    for (size_t i = 0; i < job->count && !cancelled(job); ++i) {
        struct stat info;
        if (lstat(job->sources[i], &info) != 0)
            continue;
        if (job->kind == MOVE && have_destination && info.st_dev == destination.st_dev) {
            atomic_fetch_add(&job->items_total, 1);
            continue;
        }
        char *parent = parent_path(job->sources[i]);
        int fd = parent ? open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
        if (fd >= 0) {
            job_count(job, fd, base_name(job->sources[i]), info.st_dev);
            close(fd);
        }
        free(parent);
    }
    pthread_mutex_lock(&t.lock);
    job->counted = true;
    worker_signal(true);
    pthread_mutex_unlock(&t.lock);

    for (size_t i = 0; i < job->count && !cancelled(job); ++i) {
        const char *source = job->sources[i];
        struct stat info;
        if (lstat(source, &info) != 0) {
            job_failed(job, errno, base_name(source));
            continue;
        }
        int error = 0;
        if (job->kind == DELETE) {
            job_status(job, base_name(source));
            error = remove_path(job, source);
            if (!error) {
                job_made(job, source, source);
                if (job->trash_dir) {
                    char *info_path = trash_info_path(job->trash_dir, base_name(source));
                    if (info_path)
                        unlink(info_path);
                    free(info_path);
                }
            }
        } else {
            size_t length = strlen(source);
            if (S_ISDIR(info.st_mode) && strncmp(job->destination, source, length) == 0 &&
                (job->destination[length] == '/' || job->destination[length] == 0) &&
                !(job->kind == MOVE && strcmp(job->destination, source) == 0)) {
                job_failed(job, ELOOP, base_name(source)); /* Into itself. */
                continue;
            }
            char *target = NULL;
            bool merge, replace;
            error = resolve(job, source, S_ISDIR(info.st_mode), job->destination, &target, &merge, &replace);
            if (!error && target) {
                error = job->kind == COPY ? copy_tree(job, source, &info, target, merge, replace, info.st_dev)
                                          : move_tree(job, source, &info, target, merge, replace);
                if (!error && !merge)
                    job_made(job, source, target);
                else if (!error)
                    ++job->merged;
            }
            free(target);
        }
        if (error == ECANCELED)
            break;
        if (error > 0)
            job_failed(job, error, base_name(source));
    }
}

static void *worker_main(void *unused)
{
    (void)unused;
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);
    pthread_mutex_lock(&t.lock);
    while (!t.quit) {
        /* The first that isn't paused; a cancelled one goes at once. */
        struct job *job = NULL;
        for (size_t i = 0; i < t.queue_count && !job; ++i) {
            if (!atomic_load(&t.queue[i]->paused) || atomic_load(&t.queue[i]->cancel))
                job = t.queue[i];
        }
        if (!job) {
            pthread_cond_wait(&t.wake, &t.lock);
            continue;
        }
        job->running = true;
        worker_signal(true);
        pthread_mutex_unlock(&t.lock);
        if (!atomic_load(&job->cancel))
            job_run(job);
        pthread_mutex_lock(&t.lock);
        job->running = false;
        size_t at = 0;
        while (at < t.queue_count && t.queue[at] != job)
            ++at;
        memmove(t.queue + at, t.queue + at + 1, (t.queue_count - at - 1) * sizeof *t.queue);
        --t.queue_count;
        struct job **finished = realloc(t.finished, (t.finished_count + 1) * sizeof *finished);
        if (finished) {
            t.finished = finished;
            t.finished[t.finished_count++] = job;
        } else {
            job_free(job);
        }
        worker_signal(true);
    }
    pthread_mutex_unlock(&t.lock);
    return NULL;
}

static bool worker_start(void)
{
    if (t.started)
        return true;
    t.event = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (t.event < 0)
        return false;
    t.quit = false;
    if (pthread_create(&t.thread, NULL, worker_main, NULL) != 0) {
        close(t.event);
        t.event = -1;
        return false;
    }
    t.started = true;
    return true;
}

/* The loop */

int transfer_fd(void)
{
    return t.started ? t.event : -1;
}

void transfer_dispatch(void)
{
    uint64_t count;
    (void)!read(t.event, &count, sizeof count);
    pthread_mutex_lock(&t.lock);
    bool finished = t.finished_count > 0;
    pthread_mutex_unlock(&t.lock);
    if (finished)
        ++t.finished_serial;
    services_changed(WATCH_JOBS);
}

/* Closing the window cancels what's running; nothing is left half done. */
void transfer_stop(void)
{
    if (t.started) {
        pthread_mutex_lock(&t.lock);
        t.quit = true;
        for (size_t i = 0; i < t.queue_count; ++i)
            atomic_store(&t.queue[i]->cancel, true);
        pthread_cond_broadcast(&t.wake);
        pthread_mutex_unlock(&t.lock);
        pthread_join(t.thread, NULL);
        close(t.event);
        t.event = -1;
        t.started = false;
    }
    for (size_t i = 0; i < t.queue_count; ++i)
        job_free(t.queue[i]);
    for (size_t i = 0; i < t.finished_count; ++i)
        job_free(t.finished[i]);
    free(t.queue);
    free(t.finished);
    t.queue = t.finished = NULL;
    t.queue_count = t.finished_count = 0;
    free(t.home_real);
    free(t.trash_dir);
    free(t.trash_files);
    free(t.trash_real);
    free_paths(t.writable, t.writable_count);
    t.home_real = t.trash_dir = t.trash_files = t.trash_real = NULL;
    t.writable = NULL;
    t.writable_count = 0;
    t.known = false;
}

/* Lua */

/* The paths in the table at index, normalized; raises on a bad one. */
static char **check_paths(lua_State *L, int index, size_t *count)
{
    luaL_checktype(L, index, LUA_TTABLE);
    lua_Integer length = luaL_len(L, index);
    if (length < 1)
        luaL_argerror(L, index, "no paths");
    char **paths = calloc((size_t)length, sizeof *paths);
    if (!paths)
        luaL_error(L, "out of memory");
    *count = 0;
    for (lua_Integer i = 1; i <= length; ++i) {
        lua_geti(L, index, i);
        char path[PATH_MAX];
        const char *text = lua_tostring(L, -1);
        if (!text || !fs_normalize(text, path, sizeof path) || strcmp(path, "/") == 0) {
            free_paths(paths, *count);
            luaL_argerror(L, index, "not absolute paths");
        }
        lua_pop(L, 1);
        if (!(paths[*count] = strdup(path))) {
            free_paths(paths, *count);
            luaL_error(L, "out of memory");
        }
        ++*count;
    }
    return paths;
}

/* Queue a job, taking over sources. Copy and move need the destination to
   be changeable, move and delete the sources' folders. */
static int start_job(lua_State *L, enum kind kind, char **sources, size_t count, const char *destination,
                     const char *trash_dir)
{
    if (destination && !fs_may_modify(destination)) {
        free_paths(sources, count);
        lua_pushnil(L);
        fs_push_protected(L, destination);
        return 2;
    }
    for (size_t i = 0; kind != COPY && i < count; ++i) {
        if (!parent_may_change(sources[i])) {
            char *parent = parent_path(sources[i]);
            lua_pushnil(L);
            fs_push_protected(L, parent ? parent : sources[i]);
            free(parent);
            free_paths(sources, count);
            return 2;
        }
    }
    struct job *job = calloc(1, sizeof *job);
    if (!job || !worker_start()) {
        free(job);
        free_paths(sources, count);
        lua_pushnil(L);
        lua_pushstring(L, "couldn't start a thread for it");
        return 2;
    }
    job->kind = kind;
    job->sources = sources;
    job->count = count;
    job->destination = destination ? strdup(destination) : NULL;
    job->trash_dir = trash_dir ? strdup(trash_dir) : NULL;
    pthread_mutex_lock(&t.lock);
    struct job **queue = realloc(t.queue, (t.queue_count + 1) * sizeof *queue);
    if (queue) {
        job->id = ++t.next_id;
        t.queue = queue;
        t.queue[t.queue_count++] = job;
        pthread_cond_broadcast(&t.wake);
        worker_signal(true);
    }
    pthread_mutex_unlock(&t.lock);
    if (!queue) {
        job_free(job);
        return luaL_error(L, "out of memory");
    }
    lua_pushinteger(L, job->id);
    return 1;
}

static int l_copy_or_move(lua_State *L, enum kind kind)
{
    script_no_binding(L, kind == COPY ? "fs.copy" : "fs.move");
    char folder[PATH_MAX];
    fs_check_path(L, 2, folder, sizeof folder);
    size_t count;
    char **sources = check_paths(L, 1, &count);
    return start_job(L, kind, sources, count, folder, NULL);
}

static int l_copy(lua_State *L)
{
    return l_copy_or_move(L, COPY);
}

static int l_move(lua_State *L)
{
    return l_copy_or_move(L, MOVE);
}

static bool in_trash(const char *path)
{
    know();
    char *parent = parent_path(path);
    bool inside = parent && t.trash_files && strcmp(parent, t.trash_files) == 0;
    free(parent);
    return inside;
}

static int l_delete(lua_State *L)
{
    script_no_binding(L, "fs.delete");
    size_t count;
    char **sources = check_paths(L, 1, &count);
    return start_job(L, DELETE, sources, count, NULL, in_trash(sources[0]) ? t.trash_dir : NULL);
}

static int l_empty_trash(lua_State *L)
{
    script_no_binding(L, "fs.empty_trash");
    know();
    DIR *dir = t.trash_files ? opendir(t.trash_files) : NULL;
    char **paths = NULL;
    size_t count = 0;
    struct dirent *item;
    while (dir && (item = readdir(dir))) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0)
            continue;
        char **grown = realloc(paths, (count + 1) * sizeof *grown);
        if (!grown)
            break;
        paths = grown;
        if ((paths[count] = join_path(t.trash_files, item->d_name)))
            ++count;
    }
    if (dir)
        closedir(dir);
    if (!count) {
        free(paths);
        lua_pushnil(L);
        lua_pushstring(L, "the trash is empty");
        return 2;
    }
    return start_job(L, DELETE, paths, count, NULL, t.trash_dir);
}

static const char *const kinds[] = {"copy", "move", "delete"};

static int l_jobs(lua_State *L)
{
    script_reads(L, WATCH_JOBS);
    pthread_mutex_lock(&t.lock);
    lua_createtable(L, (int)t.queue_count, 0);
    int n = 0;
    /* The running one first. */
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < t.queue_count; ++i) {
            struct job *job = t.queue[i];
            if (job->running != (pass == 0))
                continue;
            lua_createtable(L, 0, 16);
            fs_set_integer(L, "id", job->id);
            fs_set_string(L, "kind", kinds[job->kind]);
            fs_set_integer(L, "count", (long long)job->count);
            fs_set_string(L, "name", base_name(job->sources[0]));
            if (job->destination && !job->trash_dir)
                fs_set_string(L, "destination", job->destination);
            if (job->current[0])
                fs_set_string(L, "current", job->current);
            fs_set_integer(L, "bytes", atomic_load(&job->bytes_done));
            fs_set_integer(L, "total_bytes", atomic_load(&job->bytes_total));
            fs_set_integer(L, "items", atomic_load(&job->items_done));
            fs_set_integer(L, "total_items", atomic_load(&job->items_total));
            fs_set_boolean(L, "counted", job->counted);
            fs_set_boolean(L, "running", job->running);
            fs_set_boolean(L, "paused", atomic_load(&job->paused));
            fs_set_boolean(L, "cancelled", atomic_load(&job->cancel));
            if (job->asking && job->answer == ANSWER_NONE) {
                lua_createtable(L, 0, 3);
                fs_set_string(L, "source", job->ask_source ? job->ask_source : "");
                fs_set_string(L, "target", job->ask_target ? job->ask_target : "");
                fs_set_boolean(L, "folders", job->ask_directories);
                fs_set_boolean(L, "several", job->count > 1 || atomic_load(&job->items_total) > 1);
                lua_setfield(L, -2, "asking");
            }
            lua_rawseti(L, -2, ++n);
        }
    }
    pthread_mutex_unlock(&t.lock);
    return 1;
}

/* Under the lock. */
static struct job *find_job(lua_Integer id)
{
    for (size_t i = 0; i < t.queue_count; ++i) {
        if (t.queue[i]->id == id)
            return t.queue[i];
    }
    return NULL;
}

static int l_pause(lua_State *L)
{
    script_no_binding(L, "fs.pause");
    bool paused = lua_toboolean(L, 2);
    lua_Integer id = luaL_checkinteger(L, 1);
    pthread_mutex_lock(&t.lock);
    struct job *job = find_job(id);
    if (job) {
        atomic_store(&job->paused, paused);
        pthread_cond_broadcast(&t.wake);
        worker_signal(true);
    }
    pthread_mutex_unlock(&t.lock);
    lua_pushboolean(L, job != NULL);
    return 1;
}

static int l_cancel(lua_State *L)
{
    script_no_binding(L, "fs.cancel");
    lua_Integer id = luaL_checkinteger(L, 1);
    pthread_mutex_lock(&t.lock);
    struct job *job = find_job(id);
    if (job) {
        atomic_store(&job->cancel, true);
        pthread_cond_broadcast(&t.wake);
        worker_signal(true);
    }
    pthread_mutex_unlock(&t.lock);
    lua_pushboolean(L, job != NULL);
    return 1;
}

static int l_answer(lua_State *L)
{
    script_no_binding(L, "fs.answer");
    static const char *const answers[] = {"skip", "both", "replace", "cancel", NULL};
    static const enum answer values[] = {ANSWER_SKIP, ANSWER_BOTH, ANSWER_REPLACE, ANSWER_CANCEL};
    enum answer answer = values[luaL_checkoption(L, 2, NULL, answers)];
    bool all = lua_toboolean(L, 3);
    lua_Integer id = luaL_checkinteger(L, 1);
    pthread_mutex_lock(&t.lock);
    struct job *job = find_job(id);
    bool asked = job && job->asking;
    if (asked) {
        if (answer == ANSWER_CANCEL)
            atomic_store(&job->cancel, true);
        job->answer = answer;
        if (all && answer != ANSWER_CANCEL)
            job->answer_all = answer;
        pthread_cond_broadcast(&t.wake);
    }
    pthread_mutex_unlock(&t.lock);
    lua_pushboolean(L, asked);
    return 1;
}

static int l_finished(lua_State *L)
{
    script_reads(L, WATCH_JOBS);
    lua_pushinteger(L, t.finished_serial);
    return 1;
}

static const char *why(int error)
{
    return error == ELOOP    ? "a folder can't go inside itself"
         : error == EXDEV    ? "another drive is mounted in it, and was left alone"
         : error == ENOTSUP  ? "it's a special file"
         : error == EEXIST   ? "something has that name"
         : strerror(error);
}

static int l_take_finished(lua_State *L)
{
    pthread_mutex_lock(&t.lock);
    struct job **finished = t.finished;
    size_t count = t.finished_count;
    t.finished = NULL;
    t.finished_count = 0;
    pthread_mutex_unlock(&t.lock);
    lua_createtable(L, (int)count, 0);
    for (size_t i = 0; i < count; ++i) {
        struct job *job = finished[i];
        lua_createtable(L, 0, 10);
        fs_set_integer(L, "id", job->id);
        fs_set_string(L, "kind", kinds[job->kind]);
        if (job->destination && !job->trash_dir)
            fs_set_string(L, "destination", job->destination);
        fs_set_boolean(L, "trash", job->trash_dir != NULL);
        lua_createtable(L, (int)job->made_count, 0);
        for (size_t j = 0; j < job->made_count; ++j) {
            lua_createtable(L, 0, 2);
            fs_set_string(L, "from", job->made_from[j]);
            fs_set_string(L, "to", job->made[j]);
            lua_rawseti(L, -2, (lua_Integer)j + 1);
        }
        lua_setfield(L, -2, "made");
        fs_set_integer(L, "failed", (long long)job->failed);
        if (job->failed) {
            fs_set_string(L, "why", why(job->error));
            fs_set_string(L, "failed_name", job->error_name ? job->error_name : "?");
        }
        fs_set_integer(L, "skipped", (long long)job->skipped);
        fs_set_integer(L, "merged", (long long)job->merged);
        fs_set_boolean(L, "cancelled", atomic_load(&job->cancel));
        lua_rawseti(L, -2, (lua_Integer)i + 1);
        job_free(job);
    }
    free(finished);
    return 1;
}

/* Push a { path, why, code } onto the list on top. */
static void push_failure(lua_State *L, int *n, const char *path, const char *reason, const char *code)
{
    lua_createtable(L, 0, 3);
    fs_set_string(L, "path", path);
    fs_set_string(L, "why", reason);
    if (code)
        fs_set_string(L, "code", code);
    lua_rawseti(L, -2, ++*n);
}

static void push_move(lua_State *L, int *n, const char *from, const char *to)
{
    lua_createtable(L, 0, 2);
    fs_set_string(L, "from", from);
    fs_set_string(L, "to", to);
    lua_rawseti(L, -2, ++*n);
}

static int l_trash(lua_State *L)
{
    script_no_binding(L, "fs.trash");
    size_t count;
    char **paths = check_paths(L, 1, &count);
    lua_newtable(L); /* moved */
    lua_newtable(L); /* failed */
    int moved = 0, failed = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!parent_may_change(paths[i])) {
            char *parent = parent_path(paths[i]), message[PATH_MAX + 100];
            protected_message(parent ? parent : paths[i], message, sizeof message);
            push_failure(L, &failed, paths[i], message, "protected");
            free(parent);
            continue;
        }
        char *to;
        int error = trash_one(paths[i], &to);
        if (error) {
            push_failure(L, &failed, paths[i],
                         error == EXDEV ? "it's on another drive, which has no trash yet" : strerror(error),
                         error == EXDEV ? "drive" : NULL);
            continue;
        }
        lua_pushvalue(L, -2);
        push_move(L, &moved, paths[i], to);
        lua_pop(L, 1);
        free(to);
    }
    free_paths(paths, count);
    return 2;
}

static int l_restore(lua_State *L)
{
    script_no_binding(L, "fs.restore");
    size_t count;
    char **paths = check_paths(L, 1, &count);
    lua_newtable(L);
    lua_newtable(L);
    int restored = 0, failed = 0;
    for (size_t i = 0; i < count; ++i) {
        const char *name = base_name(paths[i]);
        char *origin = in_trash(paths[i]) ? trash_origin(name) : NULL;
        if (!origin) {
            push_failure(L, &failed, paths[i], "where it came from isn't known", NULL);
            continue;
        }
        char *parent = parent_path(origin);
        /* Its folder went too: make it again, as far as is allowed. */
        char *ancestor = parent ? strdup(parent) : NULL;
        struct stat info;
        while (ancestor && strcmp(ancestor, "/") != 0 && lstat(ancestor, &info) != 0) {
            char *up = parent_path(ancestor);
            free(ancestor);
            ancestor = up;
        }
        if (!ancestor || !fs_may_modify(ancestor)) {
            char message[PATH_MAX + 100];
            protected_message(parent ? parent : origin, message, sizeof message);
            push_failure(L, &failed, paths[i], message, "protected");
        } else {
            if (strcmp(ancestor, parent) != 0)
                desk_mkdirs(parent, 0777);
            int error = move_no_replace(paths[i], origin);
            if (error) {
                push_failure(L, &failed, paths[i], error == EEXIST ? "something has its name now" : strerror(error),
                             error == EEXIST ? "exists" : NULL);
            } else {
                char *info_path = trash_info_path(t.trash_dir, name);
                if (info_path)
                    unlink(info_path);
                free(info_path);
                lua_pushvalue(L, -2);
                push_move(L, &restored, paths[i], origin);
                lua_pop(L, 1);
            }
        }
        free(ancestor);
        free(parent);
        free(origin);
    }
    free_paths(paths, count);
    return 2;
}

static int l_trash_folder(lua_State *L)
{
    know();
    if (!t.trash_files)
        return 0;
    lua_pushstring(L, t.trash_files);
    return 1;
}

static int l_origin(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    char *origin = in_trash(path) ? trash_origin(base_name(path)) : NULL;
    if (!origin)
        return 0;
    lua_pushstring(L, origin);
    free(origin);
    return 1;
}

static int fail(lua_State *L, const char *reason, const char *code)
{
    lua_pushnil(L);
    lua_pushstring(L, reason);
    if (!code)
        return 2;
    lua_pushstring(L, code);
    return 3;
}

static int protected(lua_State *L, const char *path)
{
    char *parent = parent_path(path);
    lua_pushnil(L);
    fs_push_protected(L, parent ? parent : path);
    free(parent);
    lua_pushstring(L, "protected");
    return 3;
}

static int l_rename(lua_State *L)
{
    script_no_binding(L, "fs.rename");
    char from[PATH_MAX], to[PATH_MAX];
    fs_check_path(L, 1, from, sizeof from);
    fs_check_path(L, 2, to, sizeof to);
    const char *name = base_name(to);
    if (strcmp(to, "/") == 0 || strcmp(from, "/") == 0 || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return fail(L, "that isn't a name", NULL);
    if (strcmp(from, to) == 0) {
        lua_pushboolean(L, 1);
        return 1;
    }
    if (!parent_may_change(from))
        return protected(L, from);
    if (!parent_may_change(to))
        return protected(L, to);
    int error = move_no_replace(from, to);
    if (error == EEXIST)
        return fail(L, "something has that name", "exists");
    if (error == EXDEV)
        return fail(L, "it's on another drive", "drive");
    if (error)
        return fail(L, strerror(error), NULL);
    lua_pushboolean(L, 1);
    return 1;
}

static int l_unmake(lua_State *L)
{
    script_no_binding(L, "fs.unmake");
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    if (!parent_may_change(path))
        return protected(L, path);
    struct stat info;
    if (lstat(path, &info) != 0)
        return fail(L, strerror(errno), NULL);
    int error = 0;
    if (S_ISDIR(info.st_mode))
        error = rmdir(path) == 0 ? 0 : errno;
    else if (S_ISREG(info.st_mode) && info.st_size == 0)
        error = unlink(path) == 0 ? 0 : errno;
    else
        error = ENOTEMPTY;
    if (error == ENOTEMPTY || error == EEXIST)
        return fail(L, "it has something in it now", "not_empty");
    if (error)
        return fail(L, strerror(error), NULL);
    lua_pushboolean(L, 1);
    return 1;
}

static int l_writable(lua_State *L)
{
    char path[PATH_MAX];
    fs_check_path(L, 1, path, sizeof path);
    lua_pushboolean(L, fs_may_modify(path));
    return 1;
}

void transfer_register(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"copy", l_copy}, {"move", l_move}, {"delete", l_delete}, {"empty_trash", l_empty_trash},
        {"jobs", l_jobs}, {"pause", l_pause}, {"cancel", l_cancel}, {"answer", l_answer},
        {"finished", l_finished}, {"take_finished", l_take_finished},
        {"trash", l_trash}, {"restore", l_restore}, {"trash_folder", l_trash_folder}, {"origin", l_origin},
        {"rename", l_rename}, {"unmake", l_unmake}, {"writable", l_writable}, {NULL, NULL},
    };
    luaL_setfuncs(L, functions, 0);
}
