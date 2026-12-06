#define _GNU_SOURCE
#include "callia.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* `callia msg NAME WORD...` hands the words to component NAME's
   callia.on_message, through a socket in XDG_RUNTIME_DIR named for the
   Wayland display, so one callia runs per session. The client sends each
   word followed by a NUL and shuts its side; the answer is a status byte
   ('0' taken, '1' not) and a message. */

#define MESSAGE_BYTES 8192
#define MAX_WORDS 64

static struct {
    int listen;
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
} ipc = {.listen = -1};

static bool socket_path(char *path, size_t size)
{
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    const char *display = getenv("WAYLAND_DISPLAY");
    if (!runtime || runtime[0] != '/')
        return false;
    if (!display || !*display)
        display = "wayland-0";
    const char *base = strrchr(display, '/');
    base = base ? base + 1 : display;
    return snprintf(path, size, "%s/callia-%s.sock", runtime, base) < (int)size;
}

static int connect_to(const char *path)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    snprintf(address.sun_path, sizeof address.sun_path, "%s", path);
    if (connect(fd, (struct sockaddr *)&address, sizeof address) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int ipc_start(char *error, size_t error_size)
{
    if (!socket_path(ipc.path, sizeof ipc.path)) {
        snprintf(error, error_size, "XDG_RUNTIME_DIR isn't set, so `callia msg` won't reach this callia");
        return 0;
    }
    int other = connect_to(ipc.path);
    if (other >= 0) {
        close(other);
        snprintf(error, error_size, "callia is already running on this display (%s)", ipc.path);
        ipc.path[0] = 0;
        return -1;
    }
    unlink(ipc.path); /* Left by a callia that didn't get to clean up. */
    ipc.listen = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    snprintf(address.sun_path, sizeof address.sun_path, "%s", ipc.path);
    if (ipc.listen < 0 || bind(ipc.listen, (struct sockaddr *)&address, sizeof address) < 0 ||
        listen(ipc.listen, 8) < 0) {
        snprintf(error, error_size, "can't listen on %s: %s", ipc.path, strerror(errno));
        if (ipc.listen >= 0)
            close(ipc.listen);
        ipc.listen = -1;
        ipc.path[0] = 0;
        return 0;
    }
    return 1;
}

int ipc_fd(void)
{
    return ipc.listen;
}

void ipc_stop(void)
{
    if (ipc.listen >= 0)
        close(ipc.listen);
    ipc.listen = -1;
    if (ipc.path[0])
        unlink(ipc.path);
    ipc.path[0] = 0;
}

/* Read until the client shuts its side, waiting at most 200 ms in all. */
static ssize_t read_all(int fd, char *buffer, size_t size)
{
    size_t length = 0;
    double until = now_seconds() + 0.2;
    while (length < size) {
        double left = until - now_seconds();
        if (left <= 0)
            return -1;
        struct pollfd poller = {fd, POLLIN, 0};
        if (poll(&poller, 1, (int)(left * 1000) + 1) <= 0)
            return -1;
        ssize_t got = read(fd, buffer + length, size - length);
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0)
            return -1;
        if (got == 0)
            return (ssize_t)length;
        length += (size_t)got;
    }
    return -1; /* Too long. */
}

static void answer(int fd, bool taken, const char *message)
{
    char reply[512];
    int length = snprintf(reply, sizeof reply, "%c%s", taken ? '0' : '1', message);
    ssize_t written = write(fd, reply, (size_t)(length < (int)sizeof reply ? length : (int)sizeof reply - 1));
    (void)written;
}

void ipc_dispatch(void)
{
    for (;;) {
        int fd = accept4(ipc.listen, NULL, NULL, SOCK_CLOEXEC);
        if (fd < 0)
            return;
        char buffer[MESSAGE_BYTES];
        ssize_t length = read_all(fd, buffer, sizeof buffer);
        char *words[MAX_WORDS];
        int count = 0;
        if (length > 0 && buffer[length - 1] == 0) {
            for (char *word = buffer; word < buffer + length && count < MAX_WORDS; word += strlen(word) + 1)
                words[count++] = word;
        }
        if (count == 0) {
            answer(fd, false, "a message is a component's name and words");
        } else {
            char reply[256];
            bool taken = components_message(count, words, reply, sizeof reply);
            answer(fd, taken, reply);
        }
        close(fd);
    }
}

int ipc_send(int count, char **words)
{
    char path[sizeof ipc.path];
    if (!socket_path(path, sizeof path)) {
        fprintf(stderr, "callia: XDG_RUNTIME_DIR isn't set\n");
        return 1;
    }
    int fd = connect_to(path);
    if (fd < 0) {
        fprintf(stderr, "callia: callia isn't running on this display\n");
        return 1;
    }
    char buffer[MESSAGE_BYTES];
    size_t length = 0;
    for (int i = 0; i < count; ++i) {
        size_t n = strlen(words[i]) + 1;
        if (length + n > sizeof buffer) {
            fprintf(stderr, "callia: the message is too long\n");
            close(fd);
            return 1;
        }
        memcpy(buffer + length, words[i], n);
        length += n;
    }
    for (size_t sent = 0; sent < length;) {
        ssize_t n = write(fd, buffer + sent, length - sent);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            fprintf(stderr, "callia: can't send: %s\n", strerror(errno));
            close(fd);
            return 1;
        }
        sent += (size_t)n;
    }
    shutdown(fd, SHUT_WR);
    char reply[512];
    size_t got = 0;
    for (;;) {
        ssize_t n = read(fd, reply + got, sizeof reply - 1 - got);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0 || (got += (size_t)n) >= sizeof reply - 1)
            break;
    }
    close(fd);
    reply[got] = 0;
    if (got == 0) {
        fprintf(stderr, "callia: no answer\n");
        return 1;
    }
    if (reply[0] != '0') {
        fprintf(stderr, "callia: %s\n", reply + 1);
        return 1;
    }
    return 0;
}
