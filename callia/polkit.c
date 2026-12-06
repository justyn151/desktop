/* callia as the session's polkit authentication agent: what shows the
   password dialog when pkexec, or anything asking polkit for root, needs
   one.

   It registers on the system bus for its login session. polkitd then calls
   BeginAuthentication with the action, a message and the identities that
   may answer, and a cookie. The password is checked by polkit's helper, not
   here: through the socket /run/polkit/agent-helper.socket (polkit 126 and
   later, where the helper isn't setuid) or else by running the setuid
   helper. It's told the user and the cookie and then talks PAM a line at a
   time: PAM_PROMPT_ECHO_OFF asks for the password, the answer goes back as
   a line, and SUCCESS or FAILURE ends it. On SUCCESS the helper itself
   tells polkitd, and BeginAuthentication returns.

   The helper starts only once a password is given, and gets it at its
   first question: a helper left at its question counts as a failed login
   (pam_faillock locks the account after three), so a dialog cancelled
   before anything was typed mustn't have started one.

   Lua sees it as `polkit.request` (nil, or what's being asked) with
   polkit.respond(text) and polkit.cancel(); shell/polkit.lua draws it. */
#define _GNU_SOURCE
#include "callia.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <lauxlib.h>
#include <lua.h>
#include <systemd/sd-bus.h>

#define AUTHORITY "org.freedesktop.PolicyKit1"
#define AUTHORITY_PATH "/org/freedesktop/PolicyKit1/Authority"
#define AUTHORITY_INTERFACE "org.freedesktop.PolicyKit1.Authority"
#define AGENT_INTERFACE "org.freedesktop.PolicyKit1.AuthenticationAgent"
#define AGENT_PATH "/org/desk/callia/PolicyKitAgent"
#define CANCELLED "org.freedesktop.PolicyKit1.Error.Cancelled"
#define FAILED "org.freedesktop.PolicyKit1.Error.Failed"
#define HELPER_SOCKET "/run/polkit/agent-helper.socket"
#define HELPER "/usr/lib/polkit-1/polkit-agent-helper-1"
#define RETRY_SECONDS 10
#define QUEUE_MAX 8

struct request {
    sd_bus_message *call; /* BeginAuthentication, answered when it's over. */
    char *cookie, *action, *message, *icon, *command;
    char user[64], real[128];
};

static struct {
    sd_bus *bus;
    bool registered, refused; /* refused: another agent has this session. */
    char authority[64];       /* polkitd's unique name: the only caller let in. */
    double retry;
    struct request queue[QUEUE_MAX]; /* The first is the one asked. */
    size_t count;
    /* The first's helper: a socket (fd == write_fd) or a child's pipes. */
    int fd, write_fd;
    pid_t pid;
    char buffer[2048];
    size_t length;
    char prompt[256], error[256], info[256];
    char *answer; /* The password given, for the helper's first question. */
    bool echo, waiting, busy, answered;
    unsigned serial; /* A new question: the field starts empty. */
} p = {.fd = -1, .write_fd = -1, .pid = -1};

static void changed(void)
{
    services_changed(WATCH_POLKIT);
}

static void copy(char *to, size_t size, const char *from)
{
    snprintf(to, size, "%s", from ? from : "");
}

static void helper_close(void)
{
    if (p.write_fd >= 0 && p.write_fd != p.fd)
        close(p.write_fd);
    if (p.fd >= 0)
        close(p.fd);
    p.fd = p.write_fd = -1;
    if (p.pid > 0) {
        /* Its stdin closed, it ends; one still there is stopped. */
        if (waitpid(p.pid, NULL, WNOHANG) == 0) {
            kill(p.pid, SIGTERM);
            waitpid(p.pid, NULL, 0);
        }
    }
    p.pid = -1;
    p.length = 0;
    if (p.answer) {
        explicit_bzero(p.answer, strlen(p.answer));
        free(p.answer);
        p.answer = NULL;
    }
    explicit_bzero(p.buffer, sizeof p.buffer);
    p.waiting = p.busy = false;
}

static bool write_all(int fd, const char *text, size_t length)
{
    while (length > 0) {
        ssize_t n = write(fd, text, length);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        text += n;
        length -= (size_t)n;
    }
    return true;
}

/* The first request's password asked for, before any helper. */
static void ask(void)
{
    p.prompt[0] = '\0';
    p.echo = false;
    p.waiting = true;
    p.busy = false;
    ++p.serial;
}

static bool helper_start(void)
{
    struct request *r = &p.queue[0];
    p.prompt[0] = p.info[0] = '\0';
    p.busy = true; /* Until it's answered. */
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    copy(address.sun_path, sizeof address.sun_path, HELPER_SOCKET);
    if (s >= 0 && connect(s, (struct sockaddr *)&address, sizeof address) == 0) {
        p.fd = p.write_fd = s;
        char first[512];
        int n = snprintf(first, sizeof first, "%s\n%s\n", r->user, r->cookie);
        if (n < 0 || (size_t)n >= sizeof first || !write_all(s, first, (size_t)n)) {
            helper_close();
            return false;
        }
    } else {
        if (s >= 0)
            close(s);
        int in[2], out[2];
        if (pipe2(in, O_CLOEXEC) != 0)
            return false;
        if (pipe2(out, O_CLOEXEC) != 0) {
            close(in[0]), close(in[1]);
            return false;
        }
        pid_t pid = fork();
        if (pid == 0) {
            dup2(in[0], 0);
            dup2(out[1], 1);
            execl(HELPER, HELPER, r->user, (char *)NULL);
            _exit(127);
        }
        close(in[0]), close(out[1]);
        if (pid < 0) {
            close(in[1]), close(out[0]);
            return false;
        }
        p.pid = pid;
        p.fd = out[0];
        p.write_fd = in[1];
        char line[256];
        int n = snprintf(line, sizeof line, "%s\n", r->cookie);
        if (n < 0 || (size_t)n >= sizeof line || !write_all(p.write_fd, line, (size_t)n)) {
            helper_close();
            return false;
        }
    }
    fcntl(p.fd, F_SETFL, fcntl(p.fd, F_GETFL) | O_NONBLOCK);
    return true;
}

static void request_free(struct request *r)
{
    sd_bus_message_unref(r->call);
    free(r->cookie), free(r->action), free(r->message), free(r->icon), free(r->command);
    *r = (struct request){0};
}

/* The first request is over: answered, refused or cancelled. */
static void finish(const char *error, const char *why)
{
    helper_close();
    if (p.count == 0)
        return;
    struct request *r = &p.queue[0];
    if (error)
        sd_bus_reply_method_errorf(r->call, error, "%s", why);
    else
        sd_bus_reply_method_return(r->call, "");
    request_free(r);
    memmove(&p.queue[0], &p.queue[1], (p.count - 1) * sizeof *p.queue);
    p.queue[--p.count] = (struct request){0};
    p.error[0] = p.info[0] = '\0';
    p.answered = false;
    if (p.count > 0)
        ask();
    changed();
}

static void helper_line(char *line)
{
    if (strncmp(line, "PAM_PROMPT_ECHO_OFF ", 20) == 0 || strncmp(line, "PAM_PROMPT_ECHO_ON ", 19) == 0) {
        bool echo = line[17] == 'N'; /* PAM_PROMPT_ECHO_ON */
        if (p.answer && !echo) { /* Its first question: the password given. */
            size_t length = strlen(p.answer);
            p.answer[length] = '\n';
            bool ok = write_all(p.write_fd, p.answer, length + 1);
            explicit_bzero(p.answer, length + 1);
            free(p.answer);
            p.answer = NULL;
            if (!ok)
                helper_line("FAILURE");
            return;
        }
        /* Another question (a second factor, say): asked in the dialog. */
        p.echo = echo;
        copy(p.prompt, sizeof p.prompt, strchr(line, ' ') + 1);
        p.waiting = true;
        p.busy = false;
        ++p.serial;
    } else if (strncmp(line, "PAM_ERROR_MSG ", 14) == 0) {
        copy(p.error, sizeof p.error, line + 14);
    } else if (strncmp(line, "PAM_TEXT_INFO ", 14) == 0) {
        size_t used = strlen(p.info); /* Kept together: they're often one message in parts. */
        snprintf(p.info + used, sizeof p.info - used, "%s%s", used ? " " : "", line + 14);
    } else if (strcmp(line, "SUCCESS") == 0) {
        finish(NULL, NULL);
        return;
    } else if (strcmp(line, "FAILURE") == 0) {
        bool answered = p.answered;
        helper_close();
        if (!answered) { /* Failed before it asked: trying again would loop. */
            finish(FAILED, "polkit's helper failed");
            return;
        }
        /* A wrong password: ask again. */
        if (!p.error[0])
            copy(p.error, sizeof p.error, "That wasn't the password");
        p.answered = false;
        ask();
    }
    changed();
}

static void helper_read(void)
{
    for (;;) {
        if (p.length >= sizeof p.buffer - 1)
            p.length = 0; /* A line this long isn't the helper's. */
        ssize_t n = read(p.fd, p.buffer + p.length, sizeof p.buffer - 1 - p.length);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return;
        if (n <= 0) { /* It ended without SUCCESS. */
            helper_line("FAILURE");
            return;
        }
        p.length += (size_t)n;
        char *start = p.buffer, *end;
        while (p.fd >= 0 && (end = memchr(start, '\n', p.length - (size_t)(start - p.buffer)))) {
            *end = '\0';
            int before = p.fd;
            helper_line(start);
            if (p.fd != before || p.fd < 0)
                return; /* Finished, or a new helper: this buffer is done with. */
            start = end + 1;
        }
        size_t left = p.length - (size_t)(start - p.buffer);
        memmove(p.buffer, start, left);
        p.length = left;
    }
}

/* BeginAuthentication(s action_id, s message, s icon_name, a{ss} details,
   s cookie, a(sa{sv}) identities) */
/* Only polkitd asks: anyone else on the bus is refused. */
static bool from_authority(sd_bus_message *m)
{
    const char *sender = sd_bus_message_get_sender(m);
    return sender && p.authority[0] && strcmp(sender, p.authority) == 0;
}

static int method_begin(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data;
    if (!from_authority(m))
        return sd_bus_error_set(error, SD_BUS_ERROR_ACCESS_DENIED, "Only polkit asks the agent");
    const char *action, *message, *icon, *cookie;
    char *command = NULL;
    int r = sd_bus_message_read(m, "sss", &action, &message, &icon);
    if (r < 0)
        return r;
    if ((r = sd_bus_message_enter_container(m, 'a', "{ss}")) < 0)
        return r;
    const char *key, *value;
    while ((r = sd_bus_message_read(m, "{ss}", &key, &value)) > 0) {
        if (strcmp(key, "command_line") == 0 || (strcmp(key, "program") == 0 && !command)) {
            free(command);
            command = strdup(value);
        }
    }
    if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0 || (r = sd_bus_message_read(m, "s", &cookie)) < 0 ||
        (r = sd_bus_message_enter_container(m, 'a', "(sa{sv})")) < 0) {
        free(command);
        return r;
    }
    /* Who may answer: you when you're one of them, else the first user. */
    uid_t mine = getuid();
    long chosen = -1;
    while ((r = sd_bus_message_enter_container(m, 'r', "sa{sv}")) > 0) {
        const char *kind;
        if ((r = sd_bus_message_read(m, "s", &kind)) < 0 || (r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0)
            break;
        while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
            const char *name;
            uint32_t uid;
            if ((r = sd_bus_message_read(m, "s", &name)) < 0)
                break;
            if (strcmp(kind, "unix-user") == 0 && strcmp(name, "uid") == 0 &&
                sd_bus_message_read(m, "v", "u", &uid) > 0) {
                if (chosen < 0 || uid == mine)
                    chosen = uid;
            } else if ((r = sd_bus_message_skip(m, "v")) < 0) {
                break;
            }
            if ((r = sd_bus_message_exit_container(m)) < 0)
                break;
        }
        if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0 || (r = sd_bus_message_exit_container(m)) < 0)
            break;
    }
    if (r < 0) {
        free(command);
        return r;
    }
    const struct passwd *user = chosen >= 0 ? getpwuid((uid_t)chosen) : NULL;
    if (!user || p.count == QUEUE_MAX) {
        free(command);
        return sd_bus_error_set(error, FAILED, user ? "Too many requests at once" : "No user to ask");
    }
    struct request *request = &p.queue[p.count];
    *request = (struct request){
        .call = sd_bus_message_ref(m),
        .cookie = strdup(cookie), .action = strdup(action), .message = strdup(message),
        .icon = strdup(icon), .command = command,
    };
    copy(request->user, sizeof request->user, user->pw_name);
    size_t real = user->pw_gecos ? strcspn(user->pw_gecos, ",") : 0;
    if (real)
        snprintf(request->real, sizeof request->real, "%.*s", (int)real, user->pw_gecos);
    else
        copy(request->real, sizeof request->real, user->pw_name);
    if (!request->cookie || !request->action || !request->message || !request->icon) {
        request_free(request);
        return -ENOMEM;
    }
    if (++p.count == 1) {
        p.error[0] = p.info[0] = '\0';
        p.answered = false;
        ask();
    }
    changed();
    return 1; /* Answered when it's over. */
}

/* CancelAuthentication(s cookie): the one asking went away. */
static int method_cancel(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data;
    if (!from_authority(m))
        return sd_bus_error_set(error, SD_BUS_ERROR_ACCESS_DENIED, "Only polkit asks the agent");
    const char *cookie;
    int r = sd_bus_message_read(m, "s", &cookie);
    if (r < 0)
        return r;
    for (size_t i = 0; i < p.count; ++i) {
        if (strcmp(p.queue[i].cookie, cookie) != 0)
            continue;
        if (i == 0) {
            finish(CANCELLED, "Cancelled");
        } else {
            sd_bus_reply_method_errorf(p.queue[i].call, CANCELLED, "Cancelled");
            request_free(&p.queue[i]);
            memmove(&p.queue[i], &p.queue[i + 1], (p.count - i - 1) * sizeof *p.queue);
            p.queue[--p.count] = (struct request){0};
            changed();
        }
        break;
    }
    return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable agent_vtable[] = {
    SD_BUS_VTABLE_START(0),
    /* Unprivileged: polkitd runs as its own user. Who calls is checked. */
    SD_BUS_METHOD("BeginAuthentication", "sssa{ss}sa(sa{sv})", "", method_begin, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CancelAuthentication", "s", "", method_cancel, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

static int register_reply(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const sd_bus_error *failed = sd_bus_message_get_error(m);
    if (failed) {
        /* Most likely another agent has this session: it stays the one. */
        if (!p.refused)
            fprintf(stderr, "callia: not the polkit agent: %s\n", failed->message ? failed->message : failed->name);
        p.refused = true;
    } else {
        p.registered = true;
        p.refused = false;
    }
    changed();
    return 0;
}

/* The process's start time, as polkit's unix-process subject has it. */
static uint64_t start_time(void)
{
    FILE *file = fopen("/proc/self/stat", "r");
    if (!file)
        return 0;
    char line[1024];
    uint64_t value = 0;
    if (fgets(line, sizeof line, file)) {
        const char *at = strrchr(line, ')'); /* After the name, which can hold spaces. */
        for (int field = 2; at && field < 22; ++field)
            at = strchr(at + 1, ' ');
        if (at)
            value = strtoull(at + 1, NULL, 10);
    }
    fclose(file);
    return value;
}

static void agent_register(void)
{
    sd_bus_message *call = NULL;
    const char *session = getenv("XDG_SESSION_ID");
    const char *locale = getenv("LC_ALL");
    if (!locale || !locale[0])
        locale = getenv("LC_MESSAGES");
    if (!locale || !locale[0])
        locale = getenv("LANG");
    if (!locale || !locale[0])
        locale = "C";
    int r = sd_bus_message_new_method_call(p.bus, &call, AUTHORITY, AUTHORITY_PATH, AUTHORITY_INTERFACE,
                                           "RegisterAuthenticationAgent");
    if (r >= 0)
        r = sd_bus_message_open_container(call, 'r', "sa{sv}");
    if (r >= 0 && session && session[0])
        r = sd_bus_message_append(call, "sa{sv}", "unix-session", 1, "session-id", "s", session);
    else if (r >= 0)
        r = sd_bus_message_append(call, "sa{sv}", "unix-process", 2, "pid", "u", (uint32_t)getpid(), "start-time", "t",
                                  start_time());
    if (r >= 0)
        r = sd_bus_message_close_container(call);
    if (r >= 0)
        r = sd_bus_message_append(call, "ss", locale, AGENT_PATH);
    if (r >= 0)
        r = sd_bus_call_async(p.bus, NULL, call, register_reply, NULL, 0);
    if (r < 0)
        fprintf(stderr, "callia: can't register as the polkit agent: %s\n", strerror(-r));
    sd_bus_message_unref(call);
}

/* polkitd restarted: register with the new one. */
static int authority_owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *owner;
    if (sd_bus_message_read(m, "sss", NULL, NULL, &owner) > 0) {
        copy(p.authority, sizeof p.authority, owner);
        p.registered = false;
        while (p.count)
            finish(CANCELLED, "polkit went away");
        if (owner[0]) {
            p.refused = false;
            agent_register();
        }
        changed();
    }
    return 0;
}

static int owner_reply(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *owner;
    if (!sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "s", &owner) > 0)
        copy(p.authority, sizeof p.authority, owner);
    return 0;
}

static void bus_close(void)
{
    while (p.count)
        finish(CANCELLED, "Cancelled");
    p.bus = sd_bus_flush_close_unref(p.bus);
    p.authority[0] = '\0';
    if (p.registered) {
        p.registered = false;
        changed();
    }
}

static bool bus_open(void)
{
    if (sd_bus_open_system(&p.bus) < 0)
        return false;
    if (sd_bus_add_object_vtable(p.bus, NULL, AGENT_PATH, AGENT_INTERFACE, agent_vtable, NULL) < 0 ||
        sd_bus_add_match_async(p.bus, NULL,
                               "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                               "member='NameOwnerChanged',arg0='" AUTHORITY "'",
                               authority_owner, NULL, NULL) < 0 ||
        sd_bus_call_method_async(p.bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                 "GetNameOwner", owner_reply, NULL, "s", AUTHORITY) < 0)
        return false;
    agent_register();
    return true;
}

static bool active(void)
{
    return !callia_app && !callia_greeter && getenv("CALLIA_NO_POLKIT") == NULL;
}

void polkit_pollfds(struct pollfd *fds)
{
    int events = p.bus ? sd_bus_get_events(p.bus) : -1;
    int bus_fd = p.bus ? sd_bus_get_fd(p.bus) : -1;
    fds[0] = (struct pollfd){bus_fd >= 0 && events >= 0 ? bus_fd : -1, (short)(events > 0 ? events : 0), 0};
    fds[1] = (struct pollfd){p.fd, POLLIN, 0};
}

double polkit_deadline(void)
{
    if (!active())
        return -1;
    if (!p.bus)
        return p.retry;
    uint64_t timeout;
    if (sd_bus_get_timeout(p.bus, &timeout) >= 0 && timeout != UINT64_MAX)
        return (double)timeout / 1e6;
    return -1;
}

void polkit_dispatch(double now, short helper_events)
{
    if (!active())
        return;
    if (!p.bus && now >= p.retry && !bus_open()) {
        bus_close();
        p.retry = now + RETRY_SECONDS;
    }
    for (int turn = 0; p.bus && turn < 64; ++turn) {
        int r = sd_bus_process(p.bus, NULL);
        if (r < 0) {
            bus_close();
            p.retry = now + RETRY_SECONDS;
        }
        if (r <= 0)
            break;
    }
    if (p.fd >= 0 && helper_events)
        helper_read();
}

void polkit_stop(void)
{
    bus_close();
}

static int polkit_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_POLKIT);
    if (strcmp(key, "present") == 0) {
        lua_pushboolean(L, p.registered);
    } else if (strcmp(key, "request") == 0) {
        if (p.count == 0) {
            lua_pushnil(L);
            return 1;
        }
        const struct request *r = &p.queue[0];
        lua_createtable(L, 0, 12);
        lua_pushstring(L, r->action), lua_setfield(L, -2, "action");
        lua_pushstring(L, r->message), lua_setfield(L, -2, "message");
        lua_pushstring(L, r->icon), lua_setfield(L, -2, "icon");
        if (r->command)
            lua_pushstring(L, r->command), lua_setfield(L, -2, "command");
        lua_pushstring(L, r->user), lua_setfield(L, -2, "user");
        lua_pushstring(L, r->real), lua_setfield(L, -2, "real_name");
        if (p.waiting)
            lua_pushstring(L, p.prompt), lua_setfield(L, -2, "prompt");
        lua_pushboolean(L, p.echo), lua_setfield(L, -2, "echo");
        if (p.error[0])
            lua_pushstring(L, p.error), lua_setfield(L, -2, "error");
        if (p.info[0])
            lua_pushstring(L, p.info), lua_setfield(L, -2, "info");
        lua_pushboolean(L, p.busy), lua_setfield(L, -2, "busy");
        lua_pushinteger(L, p.serial), lua_setfield(L, -2, "serial");
        lua_pushinteger(L, (lua_Integer)p.count), lua_setfield(L, -2, "waiting");
    } else {
        return luaL_error(L, "polkit has present and request, not %s", key);
    }
    return 1;
}

/* polkit.respond(text): the answer to the question asked. */
static int polkit_respond(lua_State *L)
{
    script_no_binding(L, "polkit.respond()");
    size_t length;
    const char *text = luaL_checklstring(L, 1, &length);
    if (p.count == 0 || !p.waiting || memchr(text, '\n', length) || length > 4096) {
        lua_pushboolean(L, false);
        return 1;
    }
    char *line = malloc(length + 2);
    bool ok = line != NULL;
    if (!ok) {
        lua_pushboolean(L, false);
        return 1;
    }
    p.waiting = false;
    p.busy = true;
    p.error[0] = p.info[0] = '\0';
    if (ok && p.fd < 0) {
        /* The helper starts now, and gets this at its first question. */
        memcpy(line, text, length);
        line[length] = '\0';
        p.answer = line;
        p.answered = true;
        if (!helper_start())
            finish(FAILED, "polkit's helper couldn't be started");
    } else if (ok) {
        memcpy(line, text, length);
        line[length] = '\n';
        ok = write_all(p.write_fd, line, length + 1);
        explicit_bzero(line, length + 2);
        free(line);
        if (!ok)
            helper_line("FAILURE");
    }
    changed();
    lua_pushboolean(L, ok);
    return 1;
}

static int polkit_cancel(lua_State *L)
{
    script_no_binding(L, "polkit.cancel()");
    finish(CANCELLED, "Cancelled");
    return 0;
}

void polkit_lua(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"respond", polkit_respond},
        {"cancel", polkit_cancel},
        {NULL, NULL},
    };
    lua_newtable(L);
    luaL_setfuncs(L, functions, 0);
    lua_newtable(L);
    lua_pushcfunction(L, polkit_index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "polkit");
}
