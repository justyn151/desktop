/* greetd.c: `callia greeter`, the login screen's side of greetd. greetd
   does the authenticating, through PAM, as root; this asks for what it
   asks for and passes the answers on, over its socket ($GREETD_SOCK): a
   32-bit length in the machine's byte order, then that much JSON. A theme
   sees it all as the `greeter` table, and nothing else of the system.

   login(user, password, session): create_session; each question greetd
   asks gets the password once, then waits for greeter.answer (a second
   factor, an expired password); messages for the user are acknowledged
   and shown. Success there starts the session (start_session), and callia
   exits: greetd starts it once the greeter is gone. Any error cancels the
   session, so the next try starts clean. */
#define _GNU_SOURCE
#include "callia.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <lauxlib.h>
#include <lua.h>
#include <poll.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-login.h>
#include <unistd.h>

#include "desk.h"

#ifndef LOGIN_CONF
#define LOGIN_CONF "/etc/login.conf"
#endif
#ifndef LOGIN_STATE
#define LOGIN_STATE "/var/lib/login/greeter/state"
#endif
#ifndef LOGIN_SHARED
#define LOGIN_SHARED "/var/lib/login" /* Each user's shared look: USER/look.conf. */
#endif
#define USERS_MAX 128
#define IMAGES_MAX 8      /* Backgrounds decoded and kept at once. */
#define FOLDER_MAX 500    /* Images greeter.images lists. */
#define LEAVE_MAX 3.0     /* The longest a theme may hold the session back for its exit. */
#define REMEMBERED_MAX 128
#define SESSIONS_MAX 64
#define OPTIONS_MAX 256
#define MESSAGE_MAX (64 * 1024)

bool callia_greeter;
int callia_greeter_mode;

struct user {
    char *name, *real_name;
    char *avatar; /* A picture's path, or NULL: the theme draws initials. */
    char *wallpaper; /* Their shared wallpaper's copy, or NULL. */
    char *palette[16][2]; /* Their shared palette: role and #rrggbb. */
    int palette_count;
    uid_t uid;
};

/* A background asked for by path: the gallery's decoded image, and its
   blurred copy. */
struct image {
    char *path, *image, *soft;
    int width, height;
    bool failed;
    unsigned long used; /* For dropping the least recently asked for. */
};

/* What the state file remembers: the session each user last started. */
struct remembered {
    char *user, *session;
};

enum power { SUSPEND, HIBERNATE, REBOOT, POWEROFF, POWER_COUNT };
static const char *const power_names[POWER_COUNT] = {"suspend", "hibernate", "reboot", "poweroff"};
/* logind's Can* and the method, by power. */
static const char *const power_methods[POWER_COUNT][2] = {
    {"CanSuspend", "Suspend"}, {"CanHibernate", "Hibernate"}, {"CanReboot", "Reboot"}, {"CanPowerOff", "PowerOff"}};

struct session {
    char *id;   /* The file's name without .desktop: "livia". */
    char *name; /* Name=. */
    char *exec; /* Exec=, without field codes. */
    char *desktop_names; /* DesktopNames=, for XDG_CURRENT_DESKTOP. */
};

enum phase {
    IDLE,
    CREATING,  /* create_session sent, or a question answered: waiting. */
    ASKING,    /* greetd asked something the theme has to answer. */
    STARTING,  /* start_session sent. */
    DONE,      /* The session starts when callia exits. */
};

static struct {
    int fd;
    enum phase phase;
    int ignore;  /* Replies still to come to requests whose answer doesn't matter (cancel_session). */
    char *password; /* Given to the first question greetd asks, then wiped. */
    const struct session *session;
    char *error, *message, *prompt, *prompt_kind, *theme_error;
    char *default_user, *default_session, *hostname;
    int failures;
    struct session sessions[SESSIONS_MAX];
    int session_count;
    char *options[OPTIONS_MAX][2]; /* theme.conf's and its overrides', for greeter.config. */
    char *theme_directory;
    char option_paths[3][4096];
    DeskWatch watches[3]; /* Each of option_paths. */
    struct user users[USERS_MAX];
    int user_count;
    struct remembered remembered[REMEMBERED_MAX];
    int remembered_count;
    char *last_user;
    char *login_user; /* Whose login is under way: remembered when it starts. */
    /* login.conf */
    bool list_users;
    char *hide_users; /* Comma-separated. */
    long min_uid, max_uid;
    int numlock; /* -1: left as it is. */
    char *layout, *variant, *xkb_options;
    sd_bus *system; /* For logind's power actions; NULL when there's no system bus. */
    struct image images[IMAGES_MAX];
    unsigned long image_clock;
    double leave_after; /* Seconds the theme holds the session back for its exit animation. */
    double leave_at;    /* When callia goes, once the session's started; 0 before. */
    int api;            /* metadata.conf's. */
    bool check_pictures; /* --check -o: pictures decoded, for the preview. */
    /* --test: the pretend login's next step, at test_at, and how it ends. */
    double test_at;
    enum { TEST_PASS, TEST_FAIL, TEST_ASK } test_result;
    bool can[POWER_COUNT];
    int option_count;
    unsigned char *in; /* What's come in, not yet a whole message. */
    size_t in_used, in_size;
} g = {.fd = -1, .watches = {{.fd = -1}, {.fd = -1}, {.fd = -1}}};

/* Strings */

static void set_string(char **slot, const char *value)
{
    char *copy = value ? strdup(value) : NULL;
    free(*slot);
    *slot = copy;
}

static void wipe_password(void)
{
    if (!g.password)
        return;
    explicit_bzero(g.password, strlen(g.password));
    free(g.password);
    g.password = NULL;
}

/* JSON, as much as greetd's messages need: flat objects of strings. */

static bool json_put(char **buffer, size_t *used, size_t *size, const char *text, size_t length)
{
    if (*used + length + 1 > *size) {
        size_t grown_size = (*used + length + 1) * 2;
        char *grown = realloc(*buffer, grown_size);
        if (!grown)
            return false;
        *buffer = grown, *size = grown_size;
    }
    memcpy(*buffer + *used, text, length);
    *used += length;
    (*buffer)[*used] = 0;
    return true;
}

static bool json_literal(char **buffer, size_t *used, size_t *size, const char *text)
{
    return json_put(buffer, used, size, text, strlen(text));
}

static bool json_string(char **buffer, size_t *used, size_t *size, const char *text)
{
    if (!json_put(buffer, used, size, "\"", 1))
        return false;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        char escape[8];
        if (*p == '"' || *p == '\\')
            snprintf(escape, sizeof escape, "\\%c", *p);
        else if (*p < 0x20)
            snprintf(escape, sizeof escape, "\\u%04x", *p);
        else
            escape[0] = (char)*p, escape[1] = 0;
        if (!json_put(buffer, used, size, escape, strlen(escape)))
            return false;
    }
    return json_put(buffer, used, size, "\"", 1);
}

static const char *json_space(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        ++p;
    return p;
}

static void utf8_put(char **out, unsigned long code)
{
    char *o = *out;
    if (code < 0x80) {
        *o++ = (char)code;
    } else if (code < 0x800) {
        *o++ = (char)(0xc0 | code >> 6), *o++ = (char)(0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
        *o++ = (char)(0xe0 | code >> 12), *o++ = (char)(0x80 | (code >> 6 & 0x3f));
        *o++ = (char)(0x80 | (code & 0x3f));
    } else {
        *o++ = (char)(0xf0 | code >> 18), *o++ = (char)(0x80 | (code >> 12 & 0x3f));
        *o++ = (char)(0x80 | (code >> 6 & 0x3f)), *o++ = (char)(0x80 | (code & 0x3f));
    }
    *out = o;
}

static bool hex4(const char *p, const char *end, unsigned long *code)
{
    if (end - p < 4)
        return false;
    *code = 0;
    for (int i = 0; i < 4; ++i) {
        if (!isxdigit((unsigned char)p[i]))
            return false;
        *code = *code * 16 + (unsigned long)(isdigit((unsigned char)p[i]) ? p[i] - '0' : (p[i] | 32) - 'a' + 10);
    }
    return true;
}

/* A string at p (after its opening quote), decoded into a new string; p
   moves past its closing quote. NULL when it's not a valid string. */
static char *json_read_string(const char **at, const char *end)
{
    const char *p = *at;
    char *result = malloc((size_t)(end - p) * 2 + 1), *o = result; /* \uXXXX is never longer as UTF-8. */
    if (!result)
        return NULL;
    while (p < end && *p != '"') {
        if ((unsigned char)*p < 0x20)
            goto bad;
        if (*p != '\\') {
            *o++ = *p++;
            continue;
        }
        if (++p >= end)
            goto bad;
        char c = *p++;
        unsigned long code;
        switch (c) {
        case '"': case '\\': case '/': *o++ = c; break;
        case 'b': *o++ = '\b'; break;
        case 'f': *o++ = '\f'; break;
        case 'n': *o++ = '\n'; break;
        case 'r': *o++ = '\r'; break;
        case 't': *o++ = '\t'; break;
        case 'u':
            if (!hex4(p, end, &code))
                goto bad;
            p += 4;
            if (code >= 0xd800 && code < 0xdc00) { /* A surrogate pair. */
                unsigned long low;
                if (end - p < 6 || p[0] != '\\' || p[1] != 'u' || !hex4(p + 2, end, &low) || low < 0xdc00 ||
                    low > 0xdfff)
                    goto bad;
                p += 6;
                code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
            } else if (code >= 0xdc00 && code < 0xe000) {
                goto bad;
            }
            if (code == 0)
                goto bad; /* No NUL inside a C string. */
            utf8_put(&o, code);
            break;
        default: goto bad;
        }
    }
    if (p >= end)
        goto bad;
    *o = 0;
    *at = p + 1;
    return result;
bad:
    free(result);
    return NULL;
}

struct reply {
    char *type, *error_type, *description, *auth_message_type, *auth_message;
};

static void reply_free(struct reply *reply)
{
    free(reply->type), free(reply->error_type), free(reply->description);
    free(reply->auth_message_type), free(reply->auth_message);
    *reply = (struct reply){0};
}

/* A flat object: string values kept for the keys greetd uses, null or
   anything else skipped when it's a number, true, false or null. */
static bool json_parse(const char *text, size_t length, struct reply *reply)
{
    const char *p = text, *end = text + length;
    *reply = (struct reply){0};
    p = json_space(p, end);
    if (p >= end || *p++ != '{')
        return false;
    p = json_space(p, end);
    if (p < end && *p == '}')
        return true;
    for (;;) {
        p = json_space(p, end);
        if (p >= end || *p++ != '"')
            goto bad;
        char *key = json_read_string(&p, end);
        if (!key)
            goto bad;
        p = json_space(p, end);
        if (p >= end || *p++ != ':') {
            free(key);
            goto bad;
        }
        p = json_space(p, end);
        char *value = NULL;
        if (p < end && *p == '"') {
            ++p;
            if (!(value = json_read_string(&p, end))) {
                free(key);
                goto bad;
            }
        } else { /* null, true, false or a number: skipped. */
            const char *start = p;
            while (p < end && (isalnum((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.'))
                ++p;
            if (p == start) {
                free(key);
                goto bad;
            }
        }
        char **slot = strcmp(key, "type") == 0                ? &reply->type
                      : strcmp(key, "error_type") == 0        ? &reply->error_type
                      : strcmp(key, "description") == 0       ? &reply->description
                      : strcmp(key, "auth_message_type") == 0 ? &reply->auth_message_type
                      : strcmp(key, "auth_message") == 0      ? &reply->auth_message
                                                              : NULL;
        free(key);
        if (slot) {
            free(*slot);
            *slot = value;
        } else {
            free(value);
        }
        p = json_space(p, end);
        if (p < end && *p == ',') {
            ++p;
            continue;
        }
        if (p < end && *p == '}')
            return reply->type != NULL;
        goto bad;
    }
bad:
    reply_free(reply);
    return false;
}

/* The socket */

static void disconnect(void)
{
    if (g.fd >= 0)
        close(g.fd);
    g.fd = -1;
    g.in_used = 0;
    g.ignore = 0;
}

static bool connect_greetd(void)
{
    if (g.fd >= 0)
        return true;
    const char *path = getenv("GREETD_SOCK");
    if (!path || !path[0]) {
        set_string(&g.error, "greetd isn't running (no GREETD_SOCK)");
        return false;
    }
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    if (strlen(path) >= sizeof address.sun_path) {
        set_string(&g.error, "greetd's socket path is too long");
        return false;
    }
    strcpy(address.sun_path, path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&address, sizeof address) < 0) {
        char message[256];
        snprintf(message, sizeof message, "can't reach greetd: %s", strerror(errno));
        set_string(&g.error, message);
        if (fd >= 0)
            close(fd);
        return false;
    }
    g.fd = fd;
    return true;
}

/* Requests are small and the socket is local: written whole, blocking. */
static bool send_json(const char *json)
{
    if (g.fd < 0)
        return false;
    uint32_t length = (uint32_t)strlen(json);
    unsigned char header[4];
    memcpy(header, &length, 4);
    const unsigned char *parts[2] = {header, (const unsigned char *)json};
    size_t sizes[2] = {4, length};
    for (int i = 0; i < 2; ++i) {
        size_t done = 0;
        while (done < sizes[i]) {
            ssize_t wrote = send(g.fd, parts[i] + done, sizes[i] - done, MSG_NOSIGNAL);
            if (wrote < 0 && errno == EINTR)
                continue;
            if (wrote <= 0) {
                disconnect();
                return false;
            }
            done += (size_t)wrote;
        }
    }
    return true;
}

/* A request of "type" with one string field (value NULL for null); the
   buffer is wiped, as it may hold a password. */
static bool send_request(const char *type, const char *key, const char *value)
{
    char *buffer = NULL;
    size_t used = 0, size = 0;
    bool ok = json_literal(&buffer, &used, &size, "{\"type\":") && json_string(&buffer, &used, &size, type);
    if (ok && key) {
        ok = json_put(&buffer, &used, &size, ",", 1) && json_string(&buffer, &used, &size, key) &&
             json_put(&buffer, &used, &size, ":", 1) &&
             (value ? json_string(&buffer, &used, &size, value) : json_put(&buffer, &used, &size, "null", 4));
    }
    ok = ok && json_put(&buffer, &used, &size, "}", 1) && send_json(buffer);
    if (buffer) {
        explicit_bzero(buffer, size);
        free(buffer);
    }
    return ok;
}

/* Exec's next word, unquoted as the desktop entry spec has it ("a b",
   with \" \` \$ \\ inside quotes): into out, returning where the
   word after it starts, or NULL with none left. */
static const char *exec_word(const char *p, char *out)
{
    while (*p == ' ' || *p == '\t')
        ++p;
    if (!*p)
        return NULL;
    bool quoted = false;
    for (; *p && (quoted || (*p != ' ' && *p != '\t')); ++p) {
        if (*p == '"')
            quoted = !quoted;
        else if (quoted && *p == '\\' && p[1] && strchr("\"`$\\", p[1]))
            *out++ = *++p;
        else
            *out++ = *p;
    }
    *out = 0;
    return p;
}

/* The command goes as Exec's words. greetd, sourcing the profile as it
   does by default, joins them with spaces after "exec" in sh -c; without,
   it runs them as they are. Words work both ways; "sh -c CMD" would lose
   CMD's own words to the join. */
static bool send_start(const struct session *session)
{
    char *buffer = NULL;
    size_t used = 0, size = 0;
    char env[3][512];
    snprintf(env[0], sizeof env[0], "XDG_SESSION_TYPE=wayland");
    snprintf(env[1], sizeof env[1], "XDG_SESSION_DESKTOP=%s", session->id);
    snprintf(env[2], sizeof env[2], "XDG_CURRENT_DESKTOP=%s",
             session->desktop_names && session->desktop_names[0] ? session->desktop_names : session->id);
    for (char *p = env[2]; *p; ++p) /* DesktopNames=a;b; is a:b. */
        if (*p == ';')
            *p = ':';
    size_t last = strlen(env[2]);
    if (last && env[2][last - 1] == ':')
        env[2][last - 1] = 0;
    char *word = malloc(strlen(session->exec) + 1);
    bool ok = word && json_literal(&buffer, &used, &size, "{\"type\":\"start_session\",\"cmd\":[");
    const char *p = session->exec;
    for (int count = 0; ok && (p = exec_word(p, word)); ++count)
        ok = (count == 0 || json_put(&buffer, &used, &size, ",", 1)) && json_string(&buffer, &used, &size, word);
    free(word);
    ok = ok && json_literal(&buffer, &used, &size, "],\"env\":[");
    for (int i = 0; ok && i < 3; ++i)
        ok = (i == 0 || json_put(&buffer, &used, &size, ",", 1)) && json_string(&buffer, &used, &size, env[i]);
    ok = ok && json_put(&buffer, &used, &size, "]}", 2) && send_json(buffer);
    free(buffer);
    return ok;
}

/* The conversation */

static void state_save(const char *user, const char *session);

static void fail(const char *message)
{
    wipe_password();
    set_string(&g.error, message);
    set_string(&g.prompt, NULL);
    set_string(&g.prompt_kind, NULL);
    ++g.failures;
    if (g.fd >= 0 && g.phase != IDLE && g.phase != DONE && send_request("cancel_session", NULL, NULL))
        ++g.ignore;
    g.phase = IDLE;
    services_changed(WATCH_GREETER);
}

static void handle_reply(struct reply *reply)
{
    if (g.ignore > 0) {
        --g.ignore;
        return;
    }
    if (strcmp(reply->type, "error") == 0) {
        bool auth = reply->error_type && strcmp(reply->error_type, "auth_error") == 0;
        fprintf(stderr, "callia: greetd: %s\n", reply->description ? reply->description : "an error");
        fail(auth ? "That password isn't right" : reply->description ? reply->description : "greetd refused");
        return;
    }
    if (strcmp(reply->type, "success") == 0) {
        if (g.phase == CREATING) { /* Authenticated: start the session. */
            wipe_password();
            set_string(&g.message, NULL);
            if (!send_start(g.session)) {
                fail("lost greetd");
                return;
            }
            g.phase = STARTING;
        } else if (g.phase == STARTING) {
            g.phase = DONE;
            state_save(g.login_user, g.session->id);
            /* greetd starts the session once the greeter is gone: now, or
               once the theme's exit has played. */
            if (g.leave_after > 0)
                g.leave_at = now_seconds() + g.leave_after;
            else
                app_quit();
        }
        services_changed(WATCH_GREETER);
        return;
    }
    if (strcmp(reply->type, "auth_message") == 0 && g.phase == CREATING) {
        const char *kind = reply->auth_message_type ? reply->auth_message_type : "";
        const char *text = reply->auth_message ? reply->auth_message : "";
        if (strcmp(kind, "secret") == 0 || strcmp(kind, "visible") == 0) {
            if (g.password && strcmp(kind, "secret") == 0) { /* The first secret question: the password. */
                bool sent = send_request("post_auth_message_response", "response", g.password);
                wipe_password();
                if (!sent)
                    fail("lost greetd");
                return;
            }
            set_string(&g.prompt, text);
            set_string(&g.prompt_kind, kind);
            g.phase = ASKING;
        } else { /* info or error: shown, and acknowledged. */
            set_string(&g.message, text);
            if (!send_request("post_auth_message_response", "response", NULL)) {
                fail("lost greetd");
                return;
            }
        }
        services_changed(WATCH_GREETER);
        return;
    }
    fprintf(stderr, "callia: greetd: unexpected %s\n", reply->type);
}

/* --test: the pretend login's next step. */
static void test_step(void)
{
    if (g.phase == CREATING) {
        if (g.test_result == TEST_FAIL) {
            fail("That password isn't right");
            return;
        }
        if (g.test_result == TEST_ASK) {
            set_string(&g.prompt, "Verification code");
            set_string(&g.prompt_kind, "visible");
            set_string(&g.message, "Test mode: a second question, as for a one-time code");
            g.phase = ASKING;
        } else {
            char message[512];
            snprintf(message, sizeof message, "Test mode: %s would start %s now", g.login_user,
                     g.session ? g.session->name : "a session");
            set_string(&g.message, message);
            printf("%s\n", message); /* The way out may hide it. */
            fflush(stdout);
            g.phase = DONE; /* The way out plays; then it all comes back, to try again. */
            g.test_at = now_seconds() + g.leave_after + 2;
        }
    } else if (g.phase == DONE) {
        g.phase = IDLE;
        set_string(&g.message, NULL);
    }
    services_changed(WATCH_GREETER);
}

double greetd_deadline(void)
{
    double now = now_seconds();
    if (g.leave_at > 0 && now >= g.leave_at)
        app_quit();
    if (g.test_at > 0 && now >= g.test_at) {
        g.test_at = 0;
        test_step();
    }
    double soonest = g.leave_at > 0 ? g.leave_at : -1;
    if (g.test_at > 0 && (soonest < 0 || g.test_at < soonest))
        soonest = g.test_at;
    return soonest;
}

/* Backgrounds, decoded by the gallery's worker as the wallpaper is. */

static void image_decoded(const char *path, const char *image, const char *map, const char *soft, const char *error)
{
    if (map)
        render_image_drop(map);
    struct image *slot = NULL;
    for (int i = 0; i < IMAGES_MAX && !slot; ++i)
        if (g.images[i].path && strcmp(g.images[i].path, path) == 0 && !g.images[i].image)
            slot = &g.images[i];
    if (!slot) { /* Dropped while it decoded. */
        if (image)
            render_image_drop(image);
        if (soft)
            render_image_drop(soft);
        return;
    }
    if (!image) {
        fprintf(stderr, "callia: %s: %s\n", path, error ? error : "can't decode it");
        slot->failed = true;
    } else {
        slot->image = strdup(image);
        slot->soft = soft ? strdup(soft) : NULL;
        render_image_size(image, &slot->width, &slot->height);
    }
    services_changed(WATCH_GREETER);
}

/* The decoded image for path, or NULL while it decodes (or if it can't):
   the least recently asked for makes room. */
static const struct image *image_get(const char *path)
{
    struct image *slot = NULL, *oldest = &g.images[0];
    for (int i = 0; i < IMAGES_MAX; ++i) {
        if (g.images[i].path && strcmp(g.images[i].path, path) == 0)
            slot = &g.images[i];
        if (g.images[i].used < oldest->used)
            oldest = &g.images[i];
    }
    if (!slot) {
        slot = oldest;
        if (slot->image)
            render_image_drop(slot->image);
        if (slot->soft)
            render_image_drop(slot->soft);
        free(slot->path), free(slot->image), free(slot->soft);
        *slot = (struct image){.path = strdup(path)};
        if (!slot->path)
            return NULL;
        gallery_decode(path);
    }
    slot->used = ++g.image_clock;
    return slot->image ? slot : NULL;
}

int greetd_fd(void)
{
    return g.fd;
}

void greetd_dispatch(short revents)
{
    if (g.fd < 0 || !(revents & (POLLIN | POLLHUP | POLLERR)))
        return;
    if (g.in_size - g.in_used < 4096) {
        size_t size = g.in_size ? g.in_size * 2 : 8192;
        unsigned char *grown = size <= MESSAGE_MAX + 8192 ? realloc(g.in, size) : NULL;
        if (!grown) {
            disconnect();
            fail("greetd sent too much");
            return;
        }
        g.in = grown, g.in_size = size;
    }
    ssize_t got = recv(g.fd, g.in + g.in_used, g.in_size - g.in_used, MSG_DONTWAIT);
    if (got < 0 && (errno == EAGAIN || errno == EINTR))
        return;
    if (got <= 0) {
        bool busy = g.phase != IDLE && g.phase != DONE;
        disconnect();
        if (busy)
            fail("lost greetd");
        return;
    }
    g.in_used += (size_t)got;
    while (g.in_used >= 4) {
        uint32_t length;
        memcpy(&length, g.in, 4);
        if (length > MESSAGE_MAX) {
            disconnect();
            fail("greetd sent too much");
            return;
        }
        if (g.in_used < 4 + (size_t)length)
            break;
        struct reply reply;
        if (json_parse((const char *)g.in + 4, length, &reply)) {
            handle_reply(&reply);
            reply_free(&reply);
        } else {
            fprintf(stderr, "callia: greetd sent something that isn't JSON\n");
        }
        if (g.fd < 0)
            return;
        memmove(g.in, g.in + 4 + length, g.in_used - 4 - length);
        g.in_used -= 4 + (size_t)length;
    }
}

/* Sessions: /usr/share/wayland-sessions, and /usr/local's. */

struct desktop_entry {
    char *name, *exec, *desktop_names;
    bool hidden, in_entry;
};

static void desktop_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)line;
    struct desktop_entry *entry = data;
    if (!section || strcmp(section, "Desktop Entry") != 0)
        return;
    if (strcmp(key, "Name") == 0 && !entry->name)
        entry->name = strdup(value);
    else if (strcmp(key, "Exec") == 0 && !entry->exec)
        entry->exec = strdup(value);
    else if (strcmp(key, "DesktopNames") == 0 && !entry->desktop_names)
        entry->desktop_names = strdup(value);
    else if ((strcmp(key, "Hidden") == 0 || strcmp(key, "NoDisplay") == 0) && strcmp(value, "true") == 0)
        entry->hidden = true;
}

/* Exec without %f, %U and the like (none of which a session gets). */
static void strip_field_codes(char *exec)
{
    char *o = exec;
    for (char *p = exec; *p; ++p) {
        if (p[0] == '%' && p[1]) {
            if (p[1] == '%')
                *o++ = '%';
            ++p;
            continue;
        }
        *o++ = *p;
    }
    while (o > exec && o[-1] == ' ')
        --o;
    *o = 0;
}

static int session_compare(const void *a, const void *b)
{
    return strcmp(((const struct session *)a)->id, ((const struct session *)b)->id);
}

static void sessions_scan(const char *directory)
{
    DIR *dir = opendir(directory);
    if (!dir)
        return;
    struct dirent *item;
    while ((item = readdir(dir)) && g.session_count < SESSIONS_MAX) {
        size_t length = strlen(item->d_name);
        if (item->d_name[0] == '.' || length <= 8 || strcmp(item->d_name + length - 8, ".desktop") != 0)
            continue;
        char *id = strndup(item->d_name, length - 8);
        bool known = false;
        for (int i = 0; id && i < g.session_count; ++i)
            known |= strcmp(g.sessions[i].id, id) == 0; /* /usr/share's first. */
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", directory, item->d_name);
        size_t size = 0;
        char why[256];
        char *text = known || !id ? NULL : script_read(path, &size, why, sizeof why);
        struct desktop_entry entry = {0};
        if (text)
            desk_ini_parse(text, size, desktop_line, &entry);
        free(text);
        if (entry.exec)
            strip_field_codes(entry.exec);
        if (!entry.hidden && entry.exec && entry.exec[0]) {
            g.sessions[g.session_count++] = (struct session){id, entry.name ? entry.name : strdup(id), entry.exec,
                                                             entry.desktop_names};
            continue;
        }
        free(id), free(entry.name), free(entry.exec), free(entry.desktop_names);
    }
    closedir(dir);
}

static const struct session *session_find(const char *wanted)
{
    for (int i = 0; wanted && i < g.session_count; ++i)
        if (strcmp(g.sessions[i].id, wanted) == 0 || strcmp(g.sessions[i].name, wanted) == 0)
            return &g.sessions[i];
    return NULL;
}

/* /etc/login.conf: [login] theme, session and user, for now. */

struct conf {
    char **theme;
};

static void conf_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)line;
    struct conf *conf = data;
    if (section && strcmp(section, "login") != 0)
        return;
    char *end;
    if (strcmp(key, "theme") == 0 && conf->theme)
        set_string(conf->theme, value);
    else if (strcmp(key, "session") == 0)
        set_string(&g.default_session, value);
    else if (strcmp(key, "user") == 0)
        set_string(&g.default_user, value);
    else if (strcmp(key, "list_users") == 0)
        g.list_users = strcmp(value, "false") != 0;
    else if (strcmp(key, "hide_users") == 0)
        set_string(&g.hide_users, value);
    else if (strcmp(key, "min_uid") == 0 || strcmp(key, "max_uid") == 0) {
        long uid = strtol(value, &end, 10);
        if (!*end && uid >= 0)
            *(key[1] == 'i' ? &g.min_uid : &g.max_uid) = uid;
    } else if (strcmp(key, "numlock") == 0)
        g.numlock = strcmp(value, "true") == 0 ? 1 : strcmp(value, "false") == 0 ? 0 : -1;
    else if (strcmp(key, "layout") == 0)
        set_string(&g.layout, value);
    else if (strcmp(key, "variant") == 0)
        set_string(&g.variant, value);
    else if (strcmp(key, "options") == 0)
        set_string(&g.xkb_options, value);
}

/* The state: the last user, and each user's last session. */

static const char *state_path(void)
{
    const char *path = getenv("LOGIN_STATE");
    return path && path[0] ? path : LOGIN_STATE;
}

static void state_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)data, (void)line;
    if (section && strcmp(section, "login") == 0 && strcmp(key, "last_user") == 0) {
        set_string(&g.last_user, value);
    } else if (section && strcmp(section, "sessions") == 0 && g.remembered_count < REMEMBERED_MAX) {
        char *user = strdup(key), *session = strdup(value);
        if (user && session)
            g.remembered[g.remembered_count++] = (struct remembered){user, session};
        else
            free(user), free(session);
    }
}

static const char *remembered_session(const char *user)
{
    for (int i = 0; user && i < g.remembered_count; ++i)
        if (strcmp(g.remembered[i].user, user) == 0)
            return g.remembered[i].session;
    return NULL;
}

/* A user name or session id as an INI key or value: nothing that would
   break a line or a section. */
static bool state_safe(const char *text)
{
    for (const char *p = text; *p; ++p)
        if (*p == '\n' || *p == '\r' || *p == '=' || *p == '[' || *p == ']' || *p == '#' || *p == ';')
            return false;
    return text[0] != 0;
}

/* After a login: the user as the last one, and the session as theirs.
   Written whole and renamed into place; a state that can't be written is
   only said, never in the way of the login. */
static void state_save(const char *user, const char *session)
{
    if (callia_greeter_mode != GREETER_LOGIN)
        return; /* A test remembers nothing. */
    if (!user || !session || !state_safe(user) || !state_safe(session))
        return;
    bool found = false;
    for (int i = 0; i < g.remembered_count && !found; ++i) {
        if (strcmp(g.remembered[i].user, user) == 0) {
            set_string(&g.remembered[i].session, session);
            found = true;
        }
    }
    if (!found && g.remembered_count < REMEMBERED_MAX) {
        char *u = strdup(user), *v = strdup(session);
        if (u && v)
            g.remembered[g.remembered_count++] = (struct remembered){u, v};
        else
            free(u), free(v);
    }
    DeskAtomic atomic;
    int error = desk_atomic_open(&atomic, state_path(), 0644);
    if (!error) {
        fprintf(atomic.file, "# login's memory: written by the login screen.\n[login]\nlast_user = %s\n\n[sessions]\n",
                user);
        for (int i = 0; i < g.remembered_count; ++i)
            fprintf(atomic.file, "%s = %s\n", g.remembered[i].user, g.remembered[i].session);
        error = desk_atomic_commit(&atomic, true);
        desk_atomic_abort(&atomic);
    }
    if (error)
        fprintf(stderr, "callia: can't write %s: %s\n", state_path(), strerror(error));
}

/* Users: /etc/passwd's people, between min_uid and max_uid, with a shell
   one can log in with, and not in hide_users. */

static bool hidden(const char *name)
{
    if (!g.hide_users)
        return false;
    size_t length = strlen(name);
    for (const char *p = g.hide_users; *p;) {
        while (*p == ',' || *p == ' ')
            ++p;
        const char *end = p;
        while (*end && *end != ',')
            ++end;
        const char *last = end;
        while (last > p && last[-1] == ' ')
            --last;
        if ((size_t)(last - p) == length && strncmp(p, name, length) == 0)
            return true;
        p = end;
    }
    return false;
}

static bool login_shell(const char *shell)
{
    const char *base = strrchr(shell, '/');
    base = base ? base + 1 : shell;
    return shell[0] && strcmp(base, "nologin") != 0 && strcmp(base, "false") != 0;
}

/* Where SDDM and GNOME look, then login's own, readable by the greeter. */
static char *avatar_of(const char *name)
{
    const char *const formats[] = {"/var/lib/AccountsService/icons/%s", "/var/lib/login/%s/avatar.png"};
    for (size_t i = 0; i < sizeof formats / sizeof *formats; ++i) {
        char *path = NULL;
        if (asprintf(&path, formats[i], name) < 0)
            return NULL;
        if (access(path, R_OK) == 0)
            return path;
        free(path);
    }
    return NULL;
}

/* What a user shares in LOGIN_SHARED/USER/look.conf (callia writes it):
   wallpaper = FILE beside it, and the [colors] of their palette. */
struct look {
    struct user *user;
    const char *directory;
};

static void look_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)line;
    struct look *look = data;
    struct user *user = look->user;
    if ((!section || !section[0]) && strcmp(key, "wallpaper") == 0 && value[0] && !strchr(value, '/') &&
        value[0] != '.') {
        free(user->wallpaper);
        user->wallpaper = NULL;
        if (asprintf(&user->wallpaper, "%s/%s", look->directory, value) < 0 || access(user->wallpaper, R_OK) != 0) {
            free(user->wallpaper);
            user->wallpaper = NULL;
        }
    } else if (section && strcmp(section, "colors") == 0 && user->palette_count < 16 && value[0] == '#' &&
               strlen(value) == 7) {
        char *k = strdup(key), *v = strdup(value);
        if (k && v) {
            user->palette[user->palette_count][0] = k;
            user->palette[user->palette_count++][1] = v;
        } else {
            free(k), free(v);
        }
    }
}

static const char *shared_base(void)
{
    const char *base = getenv("LOGIN_SHARED");
    return base && base[0] ? base : LOGIN_SHARED;
}

static void look_load(struct user *user)
{
    char directory[4096], path[4200], why[256];
    snprintf(directory, sizeof directory, "%s/%s", shared_base(), user->name);
    snprintf(path, sizeof path, "%s/look.conf", directory);
    size_t size = 0;
    char *text = script_read(path, &size, why, sizeof why);
    if (!text)
        return;
    struct look look = {user, directory};
    desk_ini_parse(text, size, look_line, &look);
    free(text);
}

static int user_compare(const void *a, const void *b)
{
    const struct user *x = a, *y = b;
    return x->uid < y->uid ? -1 : x->uid > y->uid;
}

static void users_scan(void)
{
    setpwent();
    struct passwd *entry;
    while ((entry = getpwent()) && g.user_count < USERS_MAX) {
        if ((long)entry->pw_uid < g.min_uid || (long)entry->pw_uid > g.max_uid || !login_shell(entry->pw_shell) ||
            hidden(entry->pw_name))
            continue;
        struct user *user = &g.users[g.user_count];
        /* GECOS: the full name first, then the room and phones. */
        size_t real = entry->pw_gecos ? strcspn(entry->pw_gecos, ",") : 0;
        *user = (struct user){.name = strdup(entry->pw_name),
                              .real_name = real ? strndup(entry->pw_gecos, real) : strdup(entry->pw_name),
                              .avatar = avatar_of(entry->pw_name),
                              .uid = entry->pw_uid};
        if (user->name && user->real_name) {
            look_load(user);
            ++g.user_count;
        }
        else
            free(user->name), free(user->real_name), free(user->avatar);
    }
    endpwent();
    qsort(g.users, (size_t)g.user_count, sizeof *g.users, user_compare);
}

/* --test and --check: whoever runs it, with their picture and look, and
   two made up, so a theme shows several. */
static void users_fake(void)
{
    struct passwd *me = getpwuid(getuid());
    if (me) {
        size_t real = me->pw_gecos ? strcspn(me->pw_gecos, ",") : 0;
        g.users[0] = (struct user){.name = strdup(me->pw_name),
                                   .real_name = real ? strndup(me->pw_gecos, real) : strdup(me->pw_name),
                                   .avatar = avatar_of(me->pw_name),
                                   .uid = me->pw_uid};
        if (g.users[0].name && g.users[0].real_name) {
            look_load(&g.users[0]);
            g.user_count = 1;
        }
    }
    static const char *const made_up[][2] = {{"alice", "Alice Example"}, {"robin", "Robin Example"}};
    for (size_t i = 0; i < sizeof made_up / sizeof *made_up; ++i) {
        struct user *user = &g.users[g.user_count];
        *user = (struct user){.name = strdup(made_up[i][0]), .real_name = strdup(made_up[i][1]),
                              .uid = (uid_t)(60001 + i)};
        if (user->name && user->real_name)
            ++g.user_count;
    }
}

/* Power, through logind on the system bus. */

static void power_scan(void)
{
    if (sd_bus_open_system(&g.system) < 0) {
        g.system = NULL;
        return;
    }
    for (int i = 0; i < POWER_COUNT; ++i) {
        sd_bus_message *reply = NULL;
        const char *answer = NULL;
        if (sd_bus_call_method(g.system, "org.freedesktop.login1", "/org/freedesktop/login1",
                               "org.freedesktop.login1.Manager", power_methods[i][0], NULL, &reply, "") >= 0 &&
            sd_bus_message_read(reply, "s", &answer) >= 0)
            g.can[i] = answer && strcmp(answer, "yes") == 0;
        sd_bus_message_unref(reply);
    }
}

void greetd_keyboard(void)
{
    if (callia_greeter_mode != GREETER_LOGIN)
        return; /* The session's keyboard is the user's. */
    if ((g.layout || g.variant || g.xkb_options) && !compositor_keyboard_keymap(g.layout, g.variant, g.xkb_options))
        fprintf(stderr, "callia: the compositor can't set the keyboard; login.conf's layout doesn't apply\n");
    if (g.numlock >= 0)
        compositor_keyboard_numlock(g.numlock == 1);
}

char *greetd_start(void)
{
    char *theme = NULL;
    g.list_users = true;
    g.min_uid = 1000;
    g.max_uid = 60000;
    g.numlock = -1;
    const char *path = getenv("LOGIN_CONF");
    size_t size = 0;
    char why[256];
    char *text = script_read(path && path[0] ? path : LOGIN_CONF, &size, why, sizeof why);
    if (text) {
        struct conf conf = {&theme};
        desk_ini_parse(text, size, conf_line, &conf);
        free(text);
    }
    if (callia_greeter_mode == GREETER_LOGIN) {
        if ((text = script_read(state_path(), &size, why, sizeof why))) {
            desk_ini_parse(text, size, state_line, NULL);
            free(text);
        }
        users_scan();
        power_scan();
    } else {
        users_fake();
        for (int i = 0; i < POWER_COUNT; ++i)
            g.can[i] = true; /* Pretend: every button shows. */
    }
    if (callia_greeter_mode != GREETER_CHECK)
        gallery_start(image_decoded);
    sessions_scan("/usr/share/wayland-sessions");
    sessions_scan("/usr/local/share/wayland-sessions");
    if (!g.session_count && callia_greeter_mode != GREETER_LOGIN) { /* Something to show in a menu. */
        g.sessions[0] = (struct session){strdup("livia"), strdup("livia"), strdup("livia -s callia"), NULL};
        g.sessions[1] = (struct session){strdup("dwl"), strdup("dwl"), strdup("dwl"), NULL};
        g.session_count = 2;
    }
    qsort(g.sessions, (size_t)g.session_count, sizeof *g.sessions, session_compare);
    char host[256] = "";
    if (gethostname(host, sizeof host - 1) == 0)
        set_string(&g.hostname, host);
    /* The default: login.conf's, else livia, else the first. */
    const struct session *chosen = session_find(g.default_session);
    if (!chosen)
        chosen = session_find("livia");
    if (!chosen && g.session_count)
        chosen = &g.sessions[0];
    set_string(&g.default_session, chosen ? chosen->id : NULL);
    return theme;
}

/* A theme's metadata.conf and theme.conf */

struct metadata {
    int api;
    bool has_api;
};

static void metadata_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)section, (void)line;
    struct metadata *metadata = data;
    if (strcmp(key, "api") == 0) {
        char *end;
        long api = strtol(value, &end, 10);
        metadata->api = *end || api < 1 || api > 1000 ? 1000 : (int)api;
        metadata->has_api = true;
    }
}

static void option_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)data, (void)section, (void)line;
    for (int i = 0; i < g.option_count; ++i) {
        if (strcmp(g.options[i][0], key) == 0) { /* A later line wins. */
            set_string(&g.options[i][1], value);
            return;
        }
    }
    if (g.option_count == OPTIONS_MAX)
        return;
    char *k = strdup(key), *v = strdup(value);
    if (!k || !v) {
        free(k), free(v);
        return;
    }
    g.options[g.option_count][0] = k;
    g.options[g.option_count++][1] = v;
}

/* The theme's options: theme.conf, then theme.conf.user beside it, then
   login.conf.d/NAME.conf beside login.conf, each over the one before, so
   an update to the theme keeps what's been changed. */
static void options_load(void)
{
    const char *slash = strrchr(g.theme_directory, '/');
    const char *name = slash && slash[1] ? slash + 1 : g.theme_directory;
    const char *conf = getenv("LOGIN_CONF");
    if (!conf || !conf[0])
        conf = LOGIN_CONF;
    snprintf(g.option_paths[0], sizeof g.option_paths[0], "%s/theme.conf", g.theme_directory);
    snprintf(g.option_paths[1], sizeof g.option_paths[1], "%s/theme.conf.user", g.theme_directory);
    snprintf(g.option_paths[2], sizeof g.option_paths[2], "%s.d/%s.conf", conf, name);
    for (int i = 0; i < 3; ++i) {
        size_t size = 0;
        char why[256];
        char *text = script_read(g.option_paths[i], &size, why, sizeof why);
        if (text) {
            desk_ini_parse(text, size, option_line, NULL);
            free(text);
        }
    }
}

bool greetd_theme(const char *directory, char *error, size_t error_size)
{
    char path[4096], why[256];
    size_t size = 0;
    snprintf(path, sizeof path, "%s/metadata.conf", directory);
    char *text = script_read(path, &size, why, sizeof why);
    if (!text) {
        snprintf(error, error_size, "%s: %s", path, why);
        return false;
    }
    struct metadata metadata = {0};
    desk_ini_parse(text, size, metadata_line, &metadata);
    free(text);
    if (!metadata.has_api || metadata.api > LOGIN_API) {
        snprintf(error, error_size, "%s: %s", path,
                 metadata.has_api ? "it needs a newer login (its api is past this one's)" : "it has no api line");
        return false;
    }
    g.api = metadata.api;
    set_string(&g.theme_directory, directory);
    options_load();
    for (int i = 0; i < 3; ++i)
        desk_watch_open(&g.watches[i], g.option_paths[i]);
    return true;
}

/* The options again: true when they're different now (the theme runs again). */
static bool options_changed(void)
{
    char *before[OPTIONS_MAX][2];
    int count = g.option_count;
    memcpy(before, g.options, sizeof before);
    g.option_count = 0;
    memset(g.options, 0, sizeof g.options);
    options_load();
    bool changed = count != g.option_count;
    for (int i = 0; i < count; ++i) {
        changed |= i >= g.option_count || strcmp(before[i][0], g.options[i][0]) != 0 ||
                   strcmp(before[i][1], g.options[i][1]) != 0;
        free(before[i][0]), free(before[i][1]);
    }
    if (changed)
        fprintf(stderr, "callia: the theme's options changed\n");
    return changed;
}

void greetd_watch_pollfds(struct pollfd *fds)
{
    for (int i = 0; i < 3; ++i)
        fds[i] = (struct pollfd){g.watches[i].fd, POLLIN, 0};
}

bool greetd_watch_dispatch(const struct pollfd *fds)
{
    bool touched = false;
    for (int i = 0; i < 3; ++i)
        if (fds[i].revents)
            touched |= desk_watch_changed(&g.watches[i], fds[i].revents);
    return touched && g.theme_directory && options_changed();
}

void greetd_check_pictures(void)
{
    g.check_pictures = true;
    gallery_start(image_decoded);
}

bool greetd_images_pending(void)
{
    for (int i = 0; i < IMAGES_MAX; ++i)
        if (g.images[i].path && !g.images[i].image && !g.images[i].failed)
            return true;
    return false;
}

int greetd_theme_api(void)
{
    return g.api;
}

/* The keys a file sets, for greetd_check_options. */
struct keys {
    char *names[OPTIONS_MAX];
    int count, lines[OPTIONS_MAX];
};

static void key_line(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)section, (void)value;
    struct keys *keys = data;
    if (key && keys->count < OPTIONS_MAX && (keys->names[keys->count] = strdup(key)))
        keys->lines[keys->count++] = line;
}

static void keys_read(const char *path, struct keys *keys)
{
    size_t size = 0;
    char why[256];
    char *text = script_read(path, &size, why, sizeof why);
    if (text) {
        desk_ini_parse(text, size, key_line, keys);
        free(text);
    }
}

static void keys_free(struct keys *keys)
{
    for (int i = 0; i < keys->count; ++i)
        free(keys->names[i]);
    keys->count = 0;
}

int greetd_check_options(void)
{
    struct keys known = {0};
    keys_read(g.option_paths[0], &known);
    int unknown = 0;
    for (int f = 1; f < 3; ++f) {
        struct keys set = {0};
        keys_read(g.option_paths[f], &set);
        for (int i = 0; i < set.count; ++i) {
            bool found = false;
            for (int j = 0; j < known.count && !found; ++j)
                found = strcmp(set.names[i], known.names[j]) == 0;
            if (!found) {
                printf("  %s:%d: %s isn't one of theme.conf's options\n", g.option_paths[f], set.lines[i], set.names[i]);
                ++unknown;
            }
        }
        keys_free(&set);
    }
    keys_free(&known);
    return unknown;
}

const char *greetd_check_state(int n)
{
    static bool saved_list;
    static bool saved;
    if (!saved)
        saved_list = g.list_users, saved = true;
    g.phase = IDLE;
    g.list_users = saved_list;
    set_string(&g.error, NULL);
    set_string(&g.message, NULL);
    set_string(&g.prompt, NULL);
    set_string(&g.prompt_kind, NULL);
    switch (n) {
    case 0:
        return "the usual screen";
    case 1:
        set_string(&g.error, "That password isn't right");
        g.failures = 1;
        return "a wrong password";
    case 2:
        set_string(&g.prompt, "New password");
        set_string(&g.prompt_kind, "secret");
        g.phase = ASKING;
        return "a second secret question";
    case 3:
        set_string(&g.message, "Touch the security key");
        set_string(&g.prompt, "Verification code");
        set_string(&g.prompt_kind, "visible");
        g.phase = ASKING;
        return "a message and a visible question";
    case 4:
        g.phase = CREATING;
        return "logging in";
    case 5:
        g.phase = DONE;
        return "going into the session";
    case 6:
        g.list_users = false;
        return "list_users = false";
    default:
        return NULL;
    }
}

void greetd_theme_failed(const char *message)
{
    set_string(&g.theme_error, message);
    services_changed(WATCH_GREETER);
}

void greetd_finish(void)
{
    wipe_password();
    if (g.fd >= 0 && g.phase != IDLE && g.phase != DONE)
        send_request("cancel_session", NULL, NULL);
    disconnect();
    free(g.in);
    for (int i = 0; i < g.session_count; ++i) {
        free(g.sessions[i].id), free(g.sessions[i].name), free(g.sessions[i].exec);
        free(g.sessions[i].desktop_names);
    }
    g.session_count = 0;
    free(g.error), free(g.message), free(g.prompt), free(g.prompt_kind), free(g.theme_error);
    free(g.default_user), free(g.default_session), free(g.hostname);
    for (int i = 0; i < g.option_count; ++i)
        free(g.options[i][0]), free(g.options[i][1]);
    g.option_count = 0;
    free(g.theme_directory);
    for (int i = 0; i < 3; ++i)
        desk_watch_close(&g.watches[i]);
    for (int i = 0; i < g.user_count; ++i) {
        free(g.users[i].name), free(g.users[i].real_name), free(g.users[i].avatar), free(g.users[i].wallpaper);
        for (int j = 0; j < g.users[i].palette_count; ++j)
            free(g.users[i].palette[j][0]), free(g.users[i].palette[j][1]);
    }
    for (int i = 0; i < IMAGES_MAX; ++i)
        free(g.images[i].path), free(g.images[i].image), free(g.images[i].soft);
    g.user_count = 0;
    for (int i = 0; i < g.remembered_count; ++i)
        free(g.remembered[i].user), free(g.remembered[i].session);
    g.remembered_count = 0;
    free(g.last_user), free(g.login_user), free(g.hide_users);
    free(g.layout), free(g.variant), free(g.xkb_options);
    g.system = sd_bus_flush_close_unref(g.system);
}

/* Lua: the greeter table */

static int greeter_login(lua_State *L)
{
    script_no_binding(L, "greeter.login()");
    const char *user = luaL_checkstring(L, 1), *password = luaL_checkstring(L, 2);
    const char *wanted = luaL_optstring(L, 3, NULL);
    if (g.phase != IDLE) {
        lua_pushboolean(L, false);
        lua_pushliteral(L, "a login is already under way");
        return 2;
    }
    /* The session asked for, else the one this user last started, else the default. */
    const struct session *session = wanted ? session_find(wanted) : NULL;
    if (!wanted && !(session = session_find(remembered_session(user))))
        session = session_find(g.default_session);
    set_string(&g.message, NULL);
    set_string(&g.prompt, NULL);
    set_string(&g.prompt_kind, NULL);
    if (!user[0] || strchr(user, '\n') || strlen(user) > 256) {
        set_string(&g.error, "Type a user name");
    } else if (!session) {
        set_string(&g.error, wanted ? "There's no such session" : "There are no sessions installed");
    } else if (callia_greeter_mode != GREETER_LOGIN) {
        /* Pretend, after a moment as PAM takes: "fail" fails, "otp" asks
           a second question, anything else logs in. */
        g.session = session;
        set_string(&g.login_user, user);
        set_string(&g.error, NULL);
        g.test_result = strcmp(password, "fail") == 0 ? TEST_FAIL : strcmp(password, "otp") == 0 ? TEST_ASK : TEST_PASS;
        g.test_at = now_seconds() + 0.6;
        g.phase = CREATING;
        services_changed(WATCH_GREETER);
        lua_pushboolean(L, true);
        return 1;
    } else if (connect_greetd()) {
        wipe_password();
        g.password = strdup(password);
        g.session = session;
        set_string(&g.login_user, user);
        set_string(&g.error, NULL);
        if (g.password && send_request("create_session", "username", user)) {
            g.phase = CREATING;
            services_changed(WATCH_GREETER);
            lua_pushboolean(L, true);
            return 1;
        }
        wipe_password();
        disconnect();
        set_string(&g.error, "lost greetd");
    }
    ++g.failures;
    services_changed(WATCH_GREETER);
    lua_pushboolean(L, false);
    lua_pushstring(L, g.error);
    return 2;
}

static int greeter_answer(lua_State *L)
{
    script_no_binding(L, "greeter.answer()");
    const char *text = luaL_checkstring(L, 1);
    if (g.phase != ASKING)
        return luaL_error(L, "greeter.answer(): greetd hasn't asked anything");
    set_string(&g.prompt, NULL);
    set_string(&g.prompt_kind, NULL);
    g.phase = CREATING;
    if (callia_greeter_mode != GREETER_LOGIN) {
        set_string(&g.message, NULL);
        g.test_result = strcmp(text, "fail") == 0 ? TEST_FAIL : TEST_PASS;
        g.test_at = now_seconds() + 0.4;
    } else if (!send_request("post_auth_message_response", "response", text)) {
        fail("lost greetd");
    }
    services_changed(WATCH_GREETER);
    return 0;
}

static int greeter_cancel(lua_State *L)
{
    script_no_binding(L, "greeter.cancel()");
    if (g.phase == CREATING || g.phase == ASKING) {
        g.test_at = 0;
        wipe_password();
        if (send_request("cancel_session", NULL, NULL))
            ++g.ignore;
        g.phase = IDLE;
        set_string(&g.prompt, NULL);
        set_string(&g.prompt_kind, NULL);
        set_string(&g.message, NULL);
        services_changed(WATCH_GREETER);
    }
    return 0;
}

static int greeter_set_layout(lua_State *L)
{
    script_no_binding(L, "greeter.set_layout()");
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index < 1 || index > keyboard_layout_count())
        return luaL_error(L, "greeter.set_layout(): there's no layout %d", (int)index);
    lua_pushboolean(L, compositor_keyboard_layout((unsigned)(index - 1)));
    return 1;
}

static int greeter_power_action(lua_State *L)
{
    int which = (int)lua_tointeger(L, lua_upvalueindex(1));
    script_no_binding(L, "greeter.power's actions");
    if (callia_greeter_mode != GREETER_LOGIN) {
        char message[256];
        snprintf(message, sizeof message, "Test mode: the machine would %s now", power_names[which]);
        set_string(&g.message, message);
        services_changed(WATCH_GREETER);
        lua_pushboolean(L, true);
        return 1;
    }
    if (!g.system || !g.can[which]) {
        lua_pushboolean(L, false);
        return 1;
    }
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method(g.system, "org.freedesktop.login1", "/org/freedesktop/login1",
                               "org.freedesktop.login1.Manager", power_methods[which][1], &error, NULL, "b", 0);
    if (r < 0) {
        char message[512];
        snprintf(message, sizeof message, "Can't %s: %s", power_names[which],
                 error.message ? error.message : strerror(-r));
        set_string(&g.error, message);
        services_changed(WATCH_GREETER);
    }
    sd_bus_error_free(&error);
    lua_pushboolean(L, r >= 0);
    return 1;
}

static int greeter_leave_after(lua_State *L)
{
    double seconds = luaL_checknumber(L, 1);
    g.leave_after = seconds > LEAVE_MAX ? LEAVE_MAX : seconds > 0 ? seconds : 0;
    return 0;
}

/* greeter.image(path): { image, soft, width, height } to draw, or nil
   while it decodes or when it can't be. */
static int greeter_image(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    script_reads(L, WATCH_GREETER);
    /* --check waits for pictures only when it draws a preview. */
    const struct image *image =
        path[0] == '/' && (callia_greeter_mode != GREETER_CHECK || g.check_pictures) ? image_get(path) : NULL;
    if (!image)
        return lua_pushnil(L), 1;
    lua_createtable(L, 0, 4);
    lua_pushstring(L, image->image);
    lua_setfield(L, -2, "image");
    if (image->soft) {
        lua_pushstring(L, image->soft);
        lua_setfield(L, -2, "soft");
    }
    lua_pushinteger(L, image->width);
    lua_setfield(L, -2, "width");
    lua_pushinteger(L, image->height);
    lua_setfield(L, -2, "height");
    return 1;
}

static int path_compare(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* greeter.images(folder): the pictures in it, by name, as paths. */
static int greeter_images(lua_State *L)
{
    const char *folder = luaL_checkstring(L, 1);
    static const char *const kinds[] = {".png", ".jpg", ".jpeg", ".gif", ".webp", ".svg"};
    char *names[FOLDER_MAX];
    int count = 0;
    DIR *dir = folder[0] == '/' ? opendir(folder) : NULL;
    for (struct dirent *item; dir && count < FOLDER_MAX && (item = readdir(dir));) {
        const char *dot = strrchr(item->d_name, '.');
        bool image = false;
        for (size_t i = 0; dot && item->d_name[0] != '.' && i < sizeof kinds / sizeof *kinds; ++i)
            image |= strcasecmp(dot, kinds[i]) == 0;
        if (image && asprintf(&names[count], "%s/%s", folder, item->d_name) >= 0)
            ++count;
    }
    if (dir)
        closedir(dir);
    qsort(names, (size_t)count, sizeof *names, path_compare);
    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        lua_pushstring(L, names[i]);
        lua_rawseti(L, -2, i + 1);
        free(names[i]);
    }
    return 1;
}

static void push_or_nil(lua_State *L, const char *value)
{
    if (value)
        lua_pushstring(L, value);
    else
        lua_pushnil(L);
}

static int greeter_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    if (strcmp(key, "login") == 0) {
        lua_pushcfunction(L, greeter_login);
        return 1;
    }
    if (strcmp(key, "answer") == 0) {
        lua_pushcfunction(L, greeter_answer);
        return 1;
    }
    if (strcmp(key, "cancel") == 0) {
        lua_pushcfunction(L, greeter_cancel);
        return 1;
    }
    if (strcmp(key, "set_layout") == 0) {
        lua_pushcfunction(L, greeter_set_layout);
        return 1;
    }
    static const luaL_Reg functions[] = {
        {"leave_after", greeter_leave_after}, {"image", greeter_image}, {"images", greeter_images}};
    for (size_t i = 0; i < sizeof functions / sizeof *functions; ++i) {
        if (strcmp(key, functions[i].name) == 0) {
            lua_pushcfunction(L, functions[i].func);
            return 1;
        }
    }
    if (strcmp(key, "power") == 0) { /* What logind allows is known at start. */
        lua_createtable(L, 0, 2 * POWER_COUNT);
        for (int i = 0; i < POWER_COUNT; ++i) {
            char name[32];
            snprintf(name, sizeof name, "can_%s", power_names[i]);
            lua_pushboolean(L, g.can[i]);
            lua_setfield(L, -2, name);
            lua_pushinteger(L, i);
            lua_pushcclosure(L, greeter_power_action, 1);
            lua_setfield(L, -2, power_names[i]);
        }
        return 1;
    }
    if (strcmp(key, "users") == 0) {
        lua_createtable(L, g.user_count, 0);
        for (int i = 0; i < g.user_count; ++i) {
            const struct user *user = &g.users[i];
            lua_createtable(L, 0, 5);
            lua_pushstring(L, user->name);
            lua_setfield(L, -2, "name");
            lua_pushstring(L, user->real_name);
            lua_setfield(L, -2, "real_name");
            push_or_nil(L, user->avatar);
            lua_setfield(L, -2, "avatar");
            push_or_nil(L, remembered_session(user->name));
            lua_setfield(L, -2, "session");
            push_or_nil(L, user->wallpaper);
            lua_setfield(L, -2, "wallpaper");
            if (user->palette_count) {
                lua_createtable(L, 0, user->palette_count);
                for (int j = 0; j < user->palette_count; ++j) {
                    lua_pushstring(L, user->palette[j][1]);
                    lua_setfield(L, -2, user->palette[j][0]);
                }
                lua_setfield(L, -2, "palette");
            }
            lua_pushboolean(L, sd_uid_get_sessions(user->uid, 0, NULL) > 0);
            lua_setfield(L, -2, "logged_in");
            lua_rawseti(L, -2, i + 1);
        }
        return 1;
    }
    if (strcmp(key, "list_users") == 0) {
        lua_pushboolean(L, g.list_users);
        return 1;
    }
    script_reads(L, WATCH_GREETER);
    if (strcmp(key, "busy") == 0) {
        lua_pushboolean(L, g.phase != IDLE);
    } else if (strcmp(key, "directory") == 0) { /* The theme's folder, for its own pictures. */
        push_or_nil(L, g.theme_directory);
    } else if (strcmp(key, "leaving") == 0) { /* The session's starting: play the exit. */
        lua_pushboolean(L, g.phase == DONE);
    } else if (strcmp(key, "error") == 0) {
        push_or_nil(L, g.error);
    } else if (strcmp(key, "message") == 0) {
        push_or_nil(L, g.message);
    } else if (strcmp(key, "prompt") == 0) {
        if (!g.prompt)
            return lua_pushnil(L), 1;
        lua_createtable(L, 0, 2);
        lua_pushstring(L, g.prompt);
        lua_setfield(L, -2, "text");
        lua_pushstring(L, g.prompt_kind);
        lua_setfield(L, -2, "kind");
    } else if (strcmp(key, "failures") == 0) {
        lua_pushinteger(L, g.failures);
    } else if (strcmp(key, "user") == 0) { /* login.conf's, else the last one to log in. */
        push_or_nil(L, g.default_user ? g.default_user : g.last_user);
    } else if (strcmp(key, "layouts") == 0) {
        int count = keyboard_layout_count();
        lua_createtable(L, count, 0);
        for (int i = 0; i < count; ++i) {
            push_or_nil(L, keyboard_layout_name(i));
            lua_rawseti(L, -2, i + 1);
        }
    } else if (strcmp(key, "layout") == 0) {
        lua_pushinteger(L, keyboard_layout_current() + 1);
    } else if (strcmp(key, "capslock") == 0) {
        lua_pushboolean(L, keyboard_locked(XKB_MOD_NAME_CAPS));
    } else if (strcmp(key, "numlock") == 0) {
        lua_pushboolean(L, keyboard_locked(XKB_MOD_NAME_NUM));
    } else if (strcmp(key, "session") == 0) {
        push_or_nil(L, g.default_session);
    } else if (strcmp(key, "hostname") == 0) {
        push_or_nil(L, g.hostname);
    } else if (strcmp(key, "theme_error") == 0) {
        push_or_nil(L, g.theme_error);
    } else if (strcmp(key, "sessions") == 0) {
        lua_createtable(L, g.session_count, 0);
        for (int i = 0; i < g.session_count; ++i) {
            lua_createtable(L, 0, 2);
            lua_pushstring(L, g.sessions[i].id);
            lua_setfield(L, -2, "id");
            lua_pushstring(L, g.sessions[i].name);
            lua_setfield(L, -2, "name");
            lua_rawseti(L, -2, i + 1);
        }
    } else if (strcmp(key, "config") == 0) {
        /* theme.conf's options: true, false and numbers as themselves, the rest as text. */
        lua_createtable(L, 0, g.option_count);
        for (int i = 0; i < g.option_count; ++i) {
            const char *value = g.options[i][1];
            if (strcmp(value, "true") == 0 || strcmp(value, "false") == 0)
                lua_pushboolean(L, value[0] == 't');
            else if (isspace((unsigned char)value[0]) || !lua_stringtonumber(L, value))
                lua_pushstring(L, value);
            lua_setfield(L, -2, g.options[i][0]);
        }
    } else {
        return luaL_error(L,
                          "greeter has login, answer, cancel, set_layout, leave_after, image, images, power, users, "
                          "list_users, busy, leaving, directory, error, "
                          "message, prompt, failures, user, session, sessions, layouts, layout, capslock, numlock, "
                          "hostname, config and theme_error, not %s",
                          key);
    }
    return 1;
}

static int greeter_newindex(lua_State *L)
{
    return luaL_error(L, "greeter's fields can't be set");
}

void greeter_lua(lua_State *L)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_pushcfunction(L, greeter_index);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, greeter_newindex);
    lua_setfield(L, -2, "__newindex");
    lua_pushliteral(L, "greeter");
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "greeter");
}
