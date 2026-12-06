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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "desk.h"

#ifndef LOGIN_CONF
#define LOGIN_CONF "/etc/login.conf"
#endif
#define SESSIONS_MAX 64
#define OPTIONS_MAX 256
#define LOGIN_API 1 /* The greeter table's version: a theme's metadata.conf names the one it needs. */
#define MESSAGE_MAX (64 * 1024)

bool callia_greeter;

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
    char *options[OPTIONS_MAX][2]; /* theme.conf's, for greeter.config. */
    int option_count;
    unsigned char *in; /* What's come in, not yet a whole message. */
    size_t in_used, in_size;
} g = {.fd = -1};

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
            app_quit(); /* greetd starts the session once the greeter is gone. */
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
    if (strcmp(key, "theme") == 0 && conf->theme)
        set_string(conf->theme, value);
    else if (strcmp(key, "session") == 0)
        set_string(&g.default_session, value);
    else if (strcmp(key, "user") == 0)
        set_string(&g.default_user, value);
}

char *greetd_start(void)
{
    char *theme = NULL;
    const char *path = getenv("LOGIN_CONF");
    size_t size = 0;
    char why[256];
    char *text = script_read(path && path[0] ? path : LOGIN_CONF, &size, why, sizeof why);
    if (text) {
        struct conf conf = {&theme};
        desk_ini_parse(text, size, conf_line, &conf);
        free(text);
    }
    sessions_scan("/usr/share/wayland-sessions");
    sessions_scan("/usr/local/share/wayland-sessions");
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
    snprintf(path, sizeof path, "%s/theme.conf", directory);
    if ((text = script_read(path, &size, why, sizeof why))) {
        desk_ini_parse(text, size, option_line, NULL);
        free(text);
    }
    return true;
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
    const struct session *session = session_find(wanted ? wanted : g.default_session);
    set_string(&g.message, NULL);
    set_string(&g.prompt, NULL);
    set_string(&g.prompt_kind, NULL);
    if (!user[0] || strchr(user, '\n') || strlen(user) > 256) {
        set_string(&g.error, "Type a user name");
    } else if (!session) {
        set_string(&g.error, wanted ? "There's no such session" : "There are no sessions installed");
    } else if (connect_greetd()) {
        wipe_password();
        g.password = strdup(password);
        g.session = session;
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
    if (!send_request("post_auth_message_response", "response", text))
        fail("lost greetd");
    services_changed(WATCH_GREETER);
    return 0;
}

static int greeter_cancel(lua_State *L)
{
    script_no_binding(L, "greeter.cancel()");
    if (g.phase == CREATING || g.phase == ASKING) {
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
    script_reads(L, WATCH_GREETER);
    if (strcmp(key, "busy") == 0) {
        lua_pushboolean(L, g.phase != IDLE);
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
    } else if (strcmp(key, "user") == 0) {
        push_or_nil(L, g.default_user);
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
                          "greeter has login, answer, cancel, busy, error, message, prompt, failures, user, "
                          "session, sessions, hostname, config and theme_error, not %s",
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
