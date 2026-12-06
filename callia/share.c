/* share.c: the user's look on the login screen. The greeter runs as its
   own user and can't read anyone's home, so the shell copies what it may
   show into LOGIN_SHARED/USER/, a folder the user owns and the greeter
   can read: the wallpaper, under a name of its own, and look.conf naming
   it, with the palette's [colors]. A new wallpaper is copied first,
   look.conf is replaced to name it, then every older copy is deleted, so
   the folder only ever holds what's in use and the greeter never reads a
   copy half written.

   It's on when the folder exists and is the user's to write (login's
   make install makes one for each user) and callia.conf doesn't say
   [login] share = false; turned off, it empties the folder. */
#define _GNU_SOURCE
#include "callia.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "desk.h"

#ifndef LOGIN_SHARED
#define LOGIN_SHARED "/var/lib/login"
#endif

static char *last_look; /* What look.conf was last written with: not written again for nothing. */

static char *shared_directory(void)
{
    const char *base = getenv("LOGIN_SHARED");
    struct passwd *user = getpwuid(getuid());
    char *directory = NULL;
    if (!user || asprintf(&directory, "%s/%s", base && base[0] ? base : LOGIN_SHARED, user->pw_name) < 0)
        return NULL;
    if (access(directory, W_OK) != 0) {
        free(directory);
        return NULL;
    }
    return directory;
}

/* The copy's name: the wallpaper's path, size and time, hashed, with its
   extension, so the same picture is copied once and a changed one again. */
static bool copy_name(const char *path, const struct stat *info, char *name, size_t size)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const char *p = path; *p; ++p)
        hash = (hash ^ (unsigned char)*p) * UINT64_C(1099511628211);
    hash ^= (uint64_t)info->st_size * UINT64_C(31) ^ (uint64_t)info->st_mtim.tv_sec;
    const char *dot = strrchr(path, '.'), *slash = strrchr(path, '/');
    char extension[8] = "";
    if (dot && (!slash || dot > slash) && strlen(dot + 1) < sizeof extension) {
        for (size_t i = 0; dot[i + 1]; ++i) {
            char c = dot[i + 1];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
                return false;
            extension[i] = (char)(c | 32);
            extension[i + 1] = 0;
        }
    }
    snprintf(name, size, "wallpaper-%016llx%s%s", (unsigned long long)hash, extension[0] ? "." : "", extension);
    return true;
}

/* Copy path to directory/name through a hidden temporary file, renamed
   into place once whole. */
static bool copy_file(const char *path, const char *directory, const char *name)
{
    char target[4096], temporary[4096];
    snprintf(target, sizeof target, "%s/%s", directory, name);
    if (access(target, F_OK) == 0)
        return true; /* Already there. */
    snprintf(temporary, sizeof temporary, "%s/.%s.tmp", directory, name);
    int in = open(path, O_RDONLY | O_CLOEXEC);
    int out = in < 0 ? -1 : open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    bool ok = in >= 0 && out >= 0;
    char buffer[65536];
    for (ssize_t got; ok && (got = read(in, buffer, sizeof buffer)) != 0;) {
        if (got < 0 && errno == EINTR)
            continue;
        for (ssize_t done = 0; ok && got > 0 && done < got;) {
            ssize_t wrote = write(out, buffer + done, (size_t)(got - done));
            if (wrote < 0 && errno == EINTR)
                continue;
            ok = wrote > 0;
            done += wrote > 0 ? wrote : 0;
        }
        ok = ok && got > 0;
    }
    if (out >= 0) {
        ok = fchmod(out, 0644) == 0 && fsync(out) == 0 && ok;
        ok = close(out) == 0 && ok;
    }
    if (in >= 0)
        close(in);
    ok = ok && rename(temporary, target) == 0;
    if (!ok) {
        fprintf(stderr, "callia: can't share the wallpaper in %s: %s\n", directory, strerror(errno));
        unlink(temporary);
    }
    return ok;
}

/* Every wallpaper copy but keep, and leftover temporary files. */
static void clean(const char *directory, const char *keep)
{
    DIR *dir = opendir(directory);
    if (!dir)
        return;
    for (struct dirent *item; (item = readdir(dir));) {
        const char *name = item->d_name;
        bool copy = strncmp(name, "wallpaper-", 10) == 0 && (!keep || strcmp(name, keep) != 0);
        bool leftover = strncmp(name, ".wallpaper-", 11) == 0;
        if (copy || leftover)
            unlinkat(dirfd(dir), name, 0);
    }
    closedir(dir);
}

void share_look(void)
{
    if (callia_app || callia_greeter)
        return;
    char *directory = shared_directory();
    if (!directory)
        return;
    if (!callia_share_login) { /* Taken back: nothing of this user's is left there. */
        char look[4200];
        snprintf(look, sizeof look, "%s/look.conf", directory);
        unlink(look);
        clean(directory, NULL);
        free(last_look);
        last_look = NULL;
        free(directory);
        return;
    }
    const char *mode = NULL, *path = wallpaper_current(&mode);
    char name[64] = "";
    struct stat info;
    if (path && mode && strcmp(mode, "solid") != 0 && stat(path, &info) == 0 && S_ISREG(info.st_mode) &&
        copy_name(path, &info, name, sizeof name) && !copy_file(path, directory, name))
        name[0] = 0;

    /* look.conf: the copy's name, then the palette's [colors] as wall wrote it. */
    char *look = NULL, *palette = NULL;
    size_t size = 0;
    char why[256];
    const char *palette_path = callia_palette_path();
    if (palette_path)
        palette = script_read(palette_path, &size, why, sizeof why);
    if (asprintf(&look, "# Shared with the login screen by callia: what it may show of %s's look.\n%s%s%s\n%s",
                 getpwuid(getuid()) ? getpwuid(getuid())->pw_name : "this user", name[0] ? "wallpaper = " : "",
                 name, name[0] ? "\n" : "", palette ? palette : "") < 0)
        look = NULL;
    free(palette);
    if (look && (!last_look || strcmp(look, last_look) != 0)) {
        char target[4096];
        snprintf(target, sizeof target, "%s/look.conf", directory);
        DeskAtomic atomic;
        int error = desk_atomic_open(&atomic, target, 0644);
        if (!error) {
            fputs(look, atomic.file);
            error = desk_atomic_commit(&atomic, true);
            desk_atomic_abort(&atomic);
        }
        if (error) {
            fprintf(stderr, "callia: can't write %s: %s\n", target, strerror(error));
        } else {
            free(last_look);
            last_look = look;
            look = NULL;
            clean(directory, name[0] ? name : NULL); /* Only once look.conf names the new one. */
        }
    }
    free(look);
    free(directory);
}

void share_stop(void)
{
    free(last_look);
    last_look = NULL;
}
