#define _GNU_SOURCE
#include "callia.h"

#include <ctype.h>
#include <strings.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fts.h>
#include <limits.h>
#include <locale.h>
#include <signal.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

#include <lauxlib.h>
#include <lua.h>

/* The apps service: desktop applications and commands on PATH, matched
   and ranked, and started. The catalog, the matching and the launching are
   run's (run/run.c), kept as they were apart from the parts that drew run's
   window; callia adds icons and the Lua side at the end. */

extern char **environ;

enum { INPUT_SIZE = 16384 };

struct config {
    bool desktop_entries, path_commands, prefer_desktop_entries;
    bool case_sensitive, fuzzy;
    char terminal[64];
};

struct command {
    char *name, *path;
    size_t directory;
};

struct application {
    char *name, *path, *directory;
    char **argv;
    size_t argc;
    wchar_t *search;
    bool terminal;
    char *icon_name, *generic;
    char *desktop_id, *wm_class; /* For matching a window's app ID to it. */
    char *icon;       /* The icon's file, once looked up. */
    bool icon_looked; /* Looked up, found or not. */
};

enum match_kind { MATCH_EXACT, MATCH_PREFIX, MATCH_SUBSTRING, MATCH_FUZZY, MATCH_NONE };

struct match_quality {
    enum match_kind kind;
    int64_t score;
    bool metadata;
};

struct result {
    const char *name;
    /* Search fields use the configured case and end with an empty field. */
    wchar_t *search;
    const struct command *command;
    const struct application *application;
    size_t order;
    unsigned preference;
    struct match_quality quality;
};

struct terminal {
    char *path, *options;
    char **argv;
    size_t argc;
};

/* What run kept in its launcher, less the window. */
struct launcher {
    struct config config;
    struct command *commands;
    size_t command_count, command_capacity;
    struct application *applications;
    size_t application_count, application_capacity;
    struct terminal terminal;
    struct result *results, **matches;
    size_t result_count;
    size_t match_count, selected, page_start;
    char input[INPUT_SIZE];
    char message[160];
    bool dirty, closed;
};

static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        ++s;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        *--end = '\0';
    return s;
}

/* run's code from here to "callia's part". */

static bool parse_boolean(const char *value, bool *flag)
{
    if (!strcmp(value, "true"))
        *flag = true;
    else if (!strcmp(value, "false"))
        *flag = false;
    else
        return false;
    return true;
}

static uint32_t utf8_next(const char **text)
{
    const unsigned char *s = (const unsigned char *)*text;
    uint32_t code = *s++;
    ++*text;
    if (code < 0x80)
        return code;

    unsigned tail;
    uint32_t minimum;
    if (code >= 0xc2 && code <= 0xdf) {
        code &= 0x1f;
        tail = 1;
        minimum = 0x80;
    } else if (code >= 0xe0 && code <= 0xef) {
        code &= 0x0f;
        tail = 2;
        minimum = 0x800;
    } else if (code >= 0xf0 && code <= 0xf4) {
        code &= 0x07;
        tail = 3;
        minimum = 0x10000;
    } else {
        return 0xfffd;
    }
    while (tail--) {
        if ((*s & 0xc0) != 0x80)
            return 0xfffd;
        code = (code << 6) | (*s++ & 0x3f);
    }
    if (code < minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
        return 0xfffd;
    *text = (const char *)s;
    return code;
}

static wchar_t *search_text(wchar_t *out, const char *text, bool case_sensitive)
{
    while (*text) {
        wint_t code = (wint_t)utf8_next(&text);
        *out++ = (wchar_t)(case_sensitive ? code : towlower(code));
    }
    *out++ = L'\0';
    return out;
}

static bool add_command(struct launcher *run, const char *dir, const char *name,
                        size_t directory)
{
    if (run->command_count == run->command_capacity) {
        size_t capacity = run->command_capacity ? run->command_capacity * 2 : 256;
        struct command *commands = reallocarray(run->commands, capacity, sizeof *commands);
        if (!commands)
            return false;
        run->commands = commands;
        run->command_capacity = capacity;
    }
    struct command cmd = {.directory = directory};
    cmd.name = strdup(name);
    if (!cmd.name || asprintf(&cmd.path, "%s/%s", dir, name) < 0) {
        free(cmd.name);
        return false;
    }
    run->commands[run->command_count++] = cmd;
    return true;
}

static bool scan_directory(struct launcher *run, const char *name, size_t index)
{
    DIR *dir = opendir(name);
    if (!dir)
        return true;

    int fd = dirfd(dir);
    bool ok = true;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (entry->d_type != DT_REG && entry->d_type != DT_LNK &&
            entry->d_type != DT_UNKNOWN)
            continue;

        struct stat st;
        if (fstatat(fd, entry->d_name, &st, 0) != 0 || !S_ISREG(st.st_mode) ||
            faccessat(fd, entry->d_name, X_OK, AT_EACCESS) != 0)
            continue;
        if (!add_command(run, name, entry->d_name, index)) {
            ok = false;
            break;
        }
    }
    closedir(dir);
    return ok;
}

static int name_order(const char *a, const char *b)
{
    int order = strcoll(a, b);
    return order ? order : strcmp(a, b);
}

static int command_order(const void *a, const void *b)
{
    const struct command *left = a, *right = b;
    int order = name_order(left->name, right->name);
    if (order)
        return order;
    return (left->directory > right->directory) - (left->directory < right->directory);
}

static bool discover_commands(struct launcher *run)
{
    const char *path = getenv("PATH");
    if (!path)
        return true;
    char *list = strdup(path);
    if (!list)
        return false;
    char *rest = list, *dir;
    size_t index = 0;
    bool ok = true;
    while ((dir = strsep(&rest, ":"))) {
        if (!scan_directory(run, *dir ? dir : ".", index++)) {
            ok = false;
            break;
        }
    }
    free(list);
    if (!ok || !run->command_count)
        return ok;

    qsort(run->commands, run->command_count, sizeof *run->commands, command_order);
    size_t unique = 1;
    for (size_t i = 1; i < run->command_count; ++i) {
        struct command *cmd = &run->commands[i];
        if (!strcmp(cmd->name, run->commands[unique - 1].name)) {
            free(cmd->name);
            free(cmd->path);
        } else {
            run->commands[unique++] = *cmd;
        }
    }
    run->command_count = unique;
    return true;
}

static const char *command_path(const struct launcher *run, const char *name)
{
    if (strchr(name, '/'))
        return name;

    size_t first = 0, last = run->command_count;
    while (first < last) {
        size_t middle = first + (last - first) / 2;
        const struct command *cmd = &run->commands[middle];
        int order = name_order(name, cmd->name);
        if (!order)
            return cmd->path;
        if (order < 0)
            last = middle;
        else
            first = middle + 1;
    }
    return NULL;
}

/* Quotes may be joined within an argument. Backslashes quote one byte outside
 * single quotes, which also preserves the rest of a UTF-8 sequence verbatim. */
static const char *parse_arguments(const char *input, char *storage, char **argv)
{
    static const char spaces[] = " \t\r\n\v\f";
    const char *s = input + strspn(input, spaces);
    while (*s) {
        char quote = '\0';
        *argv++ = storage;
        while (*s && (quote || !strchr(spaces, *s))) {
            char c = *s++;
            if (c == '\\' && quote != '\'') {
                if (!*s)
                    return "Trailing backslash";
                *storage++ = *s++;
            } else if (c == quote) {
                quote = '\0';
            } else if (!quote && (c == '\'' || c == '"')) {
                quote = c;
            } else {
                *storage++ = c;
            }
        }
        if (quote)
            return "Unclosed quote";
        *storage++ = '\0';
        s += strspn(s, spaces);
    }
    *argv = NULL;
    return NULL;
}

enum desktop_status { DESKTOP_SKIP, DESKTOP_OK, DESKTOP_NOMEM };

enum desktop_key {
    ENTRY_NAME, ENTRY_GENERIC, ENTRY_KEYWORDS, ENTRY_ICON,
    ENTRY_EXEC, ENTRY_TRY_EXEC, ENTRY_TYPE, ENTRY_TERMINAL, ENTRY_HIDDEN,
    ENTRY_NO_DISPLAY, ENTRY_PATH, ENTRY_ONLY_SHOW, ENTRY_NOT_SHOW,
    ENTRY_DBUS, ENTRY_FLATPAK, ENTRY_WM_CLASS, ENTRY_KEY_COUNT,
};

enum { LOCALIZED_KEYS = ENTRY_ICON + 1, DESKTOP_FILE_LIMIT = 1024 * 1024,
       DESKTOP_EXEC_LIMIT = 128 * 1024 };

struct desktop_entry {
    char *value[ENTRY_KEY_COUNT];
    char *localized[LOCALIZED_KEYS];
    unsigned locale_rank[LOCALIZED_KEYS], locale_seen[LOCALIZED_KEYS];
    bool has_localized[LOCALIZED_KEYS];
};

struct desktop_locale {
    char *language, *country, *modifier;
};

struct desktop_file {
    char *id, *path;
    size_t directory;
};

struct desktop_files {
    struct desktop_file *items;
    size_t count, capacity;
};

static struct desktop_locale split_locale(char *locale)
{
    struct desktop_locale parts = {.language = locale};
    parts.modifier = strchr(locale, '@');
    if (parts.modifier)
        *parts.modifier++ = '\0';
    char *encoding = strchr(locale, '.');
    if (encoding)
        *encoding = '\0';
    parts.country = strchr(locale, '_');
    if (parts.country)
        *parts.country++ = '\0';
    return parts;
}

static unsigned locale_rank(const struct desktop_locale *current, char *locale)
{
    struct desktop_locale entry = split_locale(locale);
    if (strcmp(entry.language, current->language) ||
        (entry.country && (!current->country || strcmp(entry.country, current->country))) ||
        (entry.modifier && (!current->modifier || strcmp(entry.modifier, current->modifier))))
        return 0;
    return 1 + (entry.country ? 2 : 0) + (entry.modifier ? 1 : 0);
}

static bool desktop_field(struct desktop_entry *entry, const struct desktop_locale *locale,
                          char *key, char *value)
{
    static const char *const keys[ENTRY_KEY_COUNT] = {
        [ENTRY_NAME] = "Name", [ENTRY_GENERIC] = "GenericName", [ENTRY_KEYWORDS] = "Keywords",
        [ENTRY_EXEC] = "Exec", [ENTRY_TRY_EXEC] = "TryExec", [ENTRY_TYPE] = "Type",
        [ENTRY_TERMINAL] = "Terminal", [ENTRY_HIDDEN] = "Hidden",
        [ENTRY_NO_DISPLAY] = "NoDisplay", [ENTRY_PATH] = "Path",
        [ENTRY_ONLY_SHOW] = "OnlyShowIn", [ENTRY_NOT_SHOW] = "NotShowIn", [ENTRY_ICON] = "Icon",
        [ENTRY_DBUS] = "DBusActivatable", [ENTRY_FLATPAK] = "X-Flatpak",
        [ENTRY_WM_CLASS] = "StartupWMClass",
    };

    char *localized = strchr(key, '[');
    if (localized) {
        char *end = strchr(localized + 1, ']');
        if (!end || end[1] || end == localized + 1)
            return false;
        *localized++ = '\0';
        *end = '\0';
    }
    if (!*key || key[strspn(key, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-")])
        return false;

    for (size_t i = 0; i < ENTRY_KEY_COUNT; ++i) {
        if (strcmp(keys[i], key))
            continue;
        if (!localized) {
            if (entry->value[i])
                return false;
            entry->value[i] = value;
        } else {
            if (i >= LOCALIZED_KEYS)
                return false;
            entry->has_localized[i] = true;
            unsigned rank = locale_rank(locale, localized);
            if (!rank)
                break;
            if (entry->locale_seen[i] & (1u << rank))
                return false;
            entry->locale_seen[i] |= 1u << rank;
            if (rank > entry->locale_rank[i]) {
                entry->locale_rank[i] = rank;
                entry->localized[i] = value;
            }
        }
        break;
    }
    return true;
}

static enum desktop_status read_desktop(const char *path, char **contents)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return DESKTOP_SKIP;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        st.st_size > DESKTOP_FILE_LIMIT) {
        close(fd);
        return DESKTOP_SKIP;
    }
    size_t size = (size_t)st.st_size;
    char *buffer = malloc(size + 1);
    if (!buffer) {
        close(fd);
        return DESKTOP_NOMEM;
    }
    size_t offset = 0;
    while (offset < size) {
        ssize_t length = read(fd, buffer + offset, size - offset);
        if (length < 0 && errno == EINTR)
            continue;
        if (length <= 0)
            break;
        offset += (size_t)length;
    }
    close(fd);
    if (offset != size || memchr(buffer, '\0', size)) {
        free(buffer);
        return DESKTOP_SKIP;
    }
    buffer[size] = '\0';
    for (const char *p = buffer; *p;) {
        const char *start = p;
        if (utf8_next(&p) == 0xfffd && p == start + 1) {
            free(buffer);
            return DESKTOP_SKIP;
        }
    }
    *contents = buffer;
    return DESKTOP_OK;
}

static bool parse_desktop(char *file, const struct desktop_locale *locale,
                          struct desktop_entry *entry)
{
    char *line;
    bool main_group = false, in_main = false;
    while ((line = strsep(&file, "\n"))) {
        char *s = trim(line);
        if (!*s || *s == '#')
            continue;
        if (*s == '[') {
            size_t length = strlen(s);
            if (length < 3 || s[length - 1] != ']')
                return false;
            s[length - 1] = '\0';
            if (strpbrk(s + 1, "[]"))
                return false;
            if (!strcmp(s + 1, "Desktop Entry")) {
                if (main_group)
                    return false;
                main_group = in_main = true;
            } else {
                if (!main_group)
                    return false;
                in_main = false;
            }
            continue;
        }
        if (!main_group)
            return false;
        if (!in_main)
            continue;
        char *equals = strchr(s, '=');
        if (!equals)
            return false;
        *equals = '\0';
        if (!desktop_field(entry, locale, trim(s), trim(equals + 1)))
            return false;
    }

    for (size_t i = 0; i < LOCALIZED_KEYS; ++i) {
        if (entry->has_localized[i] && !entry->value[i])
            return false;
    }
    return entry->value[ENTRY_NAME] && *entry->value[ENTRY_NAME] &&
           entry->value[ENTRY_TYPE] && !strcmp(entry->value[ENTRY_TYPE], "Application") &&
           entry->value[ENTRY_EXEC] && *entry->value[ENTRY_EXEC];
}

/* Return the end of the decoded value. List separators become NUL bytes. */
static char *decode_desktop_value(char *text, bool list)
{
    if (!text)
        return NULL;
    char *out = text;
    while (*text) {
        char c = *text++;
        if (c == '\\') {
            switch (*text) {
            case 's': c = ' '; break;
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case '\\': c = '\\'; break;
            case ';':
                if (!list)
                    return NULL;
                c = ';';
                break;
            default:
                return NULL;
            }
            ++text;
        } else if (list && c == ';') {
            c = '\0';
        }
        *out++ = c;
    }
    *out++ = '\0';
    return out;
}

static bool list_contains(const char *list, const char *end,
                          const char *name, size_t length)
{
    for (const char *p = list; p && p < end;) {
        size_t item_length = strlen(p);
        if (item_length == length && !memcmp(p, name, length))
            return true;
        p += item_length + 1;
    }
    return false;
}

static bool desktop_visible(char *only, char *except)
{
    char *only_end = decode_desktop_value(only, true);
    char *except_end = decode_desktop_value(except, true);
    if ((only && !only_end) || (except && !except_end))
        return false;
    const char *current = getenv("XDG_CURRENT_DESKTOP");
    while (current && *current) {
        size_t length = strcspn(current, ":");
        if (length && list_contains(except, except_end, current, length))
            return false;
        if (length && list_contains(only, only_end, current, length))
            return true;
        current += length;
        if (*current)
            ++current;
    }
    return only == NULL;
}

static const char *executable_path(const struct launcher *run, const char *name)
{
    if (!strchr(name, '/'))
        return command_path(run, name);

    struct stat st;
    if (stat(name, &st) || !S_ISREG(st.st_mode) ||
        faccessat(AT_FDCWD, name, X_OK, AT_EACCESS))
        return NULL;
    return name;
}

static bool try_exec_available(const struct launcher *run, const char *name)
{
    if (*name == '/' || !strchr(name, '/'))
        return executable_path(run, name) != NULL;

    const char *path = getenv("PATH");
    if (!path)
        return false;
    char *dirs = strdup(path);
    if (!dirs)
        return false;
    bool available = false;
    char *rest = dirs, *dir;
    while ((dir = strsep(&rest, ":"))) {
        char *candidate;
        if (asprintf(&candidate, "%s/%s", *dir ? dir : ".", name) < 0)
            break;
        available = executable_path(run, candidate) != NULL;
        free(candidate);
        if (available)
            break;
    }
    free(dirs);
    return available;
}

static char *absolute_path(const char *path, const char *cwd)
{
    if (*path == '/')
        return strdup(path);
    char *absolute;
    if (!cwd || asprintf(&absolute, "%s/%s", cwd, path) < 0)
        return NULL;
    return absolute;
}

struct exec_arguments {
    char **argv;
    size_t count, capacity, bytes;
};

static enum desktop_status append_argument(struct exec_arguments *args,
                                           const char *text, size_t length)
{
    if (length >= DESKTOP_EXEC_LIMIT - args->bytes)
        return DESKTOP_SKIP;
    if (args->count + 2 > args->capacity) {
        size_t capacity = args->capacity ? 2 * args->capacity : 8;
        char **argv = reallocarray(args->argv, capacity, sizeof *argv);
        if (!argv)
            return DESKTOP_NOMEM;
        args->argv = argv;
        args->capacity = capacity;
    }
    char *argument = strndup(text, length);
    if (!argument)
        return DESKTOP_NOMEM;
    args->argv[args->count++] = argument;
    args->argv[args->count] = NULL;
    args->bytes += length + 1;
    return DESKTOP_OK;
}

static const char exec_reserved[] = "\"'\\><~|&;$*?#()`";

/* General desktop value escapes have already been decoded at this point. */
static bool read_exec_word(char **rest, char **word, bool *quoted)
{
    char *p = *rest;
    *quoted = *p == '"';
    if (*quoted) {
        *word = ++p;
        char *out = p;
        while (*p && *p != '"') {
            char c = *p++;
            if (c == '\\') {
                if (!*p || !strchr("\"\\$`", *p))
                    return false;
                c = *p++;
            } else if (c == '$' || c == '`') {
                return false;
            }
            *out++ = c;
        }
        if (*p != '"' || (p[1] && p[1] != ' ' && p[1] != '\t'))
            return false;
        *rest = p + 1;
        *out = '\0';
    } else {
        *word = p;
        while (*p && *p != ' ' && *p != '\t') {
            unsigned char c = (unsigned char)*p++;
            if (c < 0x20 || c == 0x7f || strchr(exec_reserved, c))
                return false;
        }
        *rest = *p ? p + 1 : p;
        *p = '\0';
    }
    return true;
}

/* Flatpak exports arguments using GLib shell quoting, including quoted
 * fragments attached to options. Decode only the quoting into argv. */
static bool read_flatpak_word(char **rest, char **word, bool *quoted)
{
    char *p = *rest, *out = p;
    char quote = '\0';
    *word = p;
    *quoted = false;
    while (*p && (quote || (*p != ' ' && *p != '\t'))) {
        char c = *p++;
        if (c == quote) {
            quote = '\0';
        } else if (!quote && (c == '\'' || c == '"')) {
            quote = c;
            *quoted = true;
        } else if (c == '\\' && quote != '\'') {
            if (!*p)
                return false;
            if (!quote || strchr("\"\\$`", *p))
                c = *p++;
            *out++ = c;
        } else {
            if (!quote && ((unsigned char)c < 0x20 || c == 0x7f || strchr(exec_reserved, c)))
                return false;
            *out++ = c;
        }
    }
    if (quote)
        return false;
    *rest = *p ? p + 1 : p;
    *out = '\0';
    return true;
}

static bool flatpak_command(const struct exec_arguments *args, bool exported)
{
    const char *program = args->argv[0];
    const char *slash = strrchr(program, '/');
    return !strcmp(args->argv[1], "run") &&
           (exported || !strcmp(slash ? slash + 1 : program, "flatpak"));
}

static void remove_empty_forwarding_groups(struct exec_arguments *args)
{
    size_t first = 2;
    bool forwarding = false;
    /* Exported commands put the run options before the application ID. */
    while (first < args->count && args->argv[first][0] == '-') {
        const char *option = args->argv[first++];
        if (!strcmp(option, "--"))
            break;
        if (!strcmp(option, "--file-forwarding"))
            forwarding = true;
    }
    if (!forwarding || first == args->count)
        return;

    size_t out = ++first;
    bool inside_group = false;
    for (size_t i = first; i < args->count; ++i) {
        bool marker = !strcmp(args->argv[i], "@@") || !strcmp(args->argv[i], "@@u");
        if (marker && !inside_group && i + 1 < args->count &&
            !strcmp(args->argv[i + 1], "@@")) {
            free(args->argv[i]);
            free(args->argv[++i]);
            continue;
        }
        if (marker)
            inside_group = !inside_group;
        args->argv[out++] = args->argv[i];
    }
    args->argv[out] = NULL;
    args->count = out;
}

static enum desktop_status parse_exec(char *exec, const char *name, const char *desktop_path,
                                      const char *icon, bool exported, struct exec_arguments *args)
{
    if (strlen(exec) >= DESKTOP_EXEC_LIMIT)
        return DESKTOP_SKIP;
    char expanded[DESKTOP_EXEC_LIMIT];
    bool file_code_seen = false, flatpak_run = false;
    for (char *rest = exec + strspn(exec, " \t"); *rest; rest += strspn(rest, " \t")) {
        char *word;
        bool quoted;
        bool valid = flatpak_run ? read_flatpak_word(&rest, &word, &quoted)
                                 : read_exec_word(&rest, &word, &quoted);
        if (!valid)
            return DESKTOP_SKIP;
        bool first = args->count == 0;
        if (!quoted && !strcmp(word, "%i")) {
            if (first)
                return DESKTOP_SKIP;
            if (icon && *icon) {
                enum desktop_status status = append_argument(args, "--icon", sizeof "--icon" - 1);
                if (status == DESKTOP_OK)
                    status = append_argument(args, icon, strlen(icon));
                if (status != DESKTOP_OK)
                    return status;
            }
            continue;
        }

        bool steam_uri = !strncmp(word, "steam://", sizeof "steam://" - 1);
        size_t length = 0;
        for (const char *p = word; *p;) {
            const char *part = p;
            size_t count = 1;
            if (*p == '%' && steam_uri && isxdigit((unsigned char)p[1]) &&
                isxdigit((unsigned char)p[2])) {
                /* Preserve percent-encoded bytes in Steam launch links. */
                count = 3;
                p += count;
            } else if (*p++ == '%') {
                char code = *p;
                if (!code)
                    return DESKTOP_SKIP;
                ++p;
                if (code != '%') {
                    if (first || quoted)
                        return DESKTOP_SKIP;
                    if (code == 'c' || code == 'k') {
                        part = code == 'c' ? name : desktop_path;
                        count = strlen(part);
                    } else if (strchr("fFuU", code)) {
                        bool standalone = p == word + 2 && !*p;
                        if ((file_code_seen && !flatpak_run) ||
                            ((code == 'F' || code == 'U') && !standalone))
                            return DESKTOP_SKIP;
                        file_code_seen = true;
                        continue;
                    } else if (strchr("dDnNvm", code)) {
                        continue;
                    } else {
                        return DESKTOP_SKIP;
                    }
                }
            }
            if (count >= sizeof expanded - length)
                return DESKTOP_SKIP;
            memcpy(expanded + length, part, count);
            length += count;
        }
        if (first && !length)
            return DESKTOP_SKIP;
        if (length || !*word) {
            expanded[length] = '\0';
            enum desktop_status status = append_argument(args, expanded, length);
            if (status != DESKTOP_OK)
                return status;
            if (args->count == 2)
                flatpak_run = flatpak_command(args, exported);
        }
    }
    if (flatpak_run)
        remove_empty_forwarding_groups(args);
    return args->count ? DESKTOP_OK : DESKTOP_SKIP;
}

static wchar_t *desktop_search(const char *name, const char *program, const char *generic,
                               const char *keywords, const char *keywords_end,
                               bool case_sensitive)
{
    size_t size = strlen(name) + strlen(program) + 3;
    if (generic && *generic)
        size += strlen(generic) + 1;
    if (keywords)
        size += (size_t)(keywords_end - keywords);
    wchar_t *fields = reallocarray(NULL, size, sizeof *fields);
    if (!fields)
        return NULL;

    wchar_t *out = search_text(fields, name, case_sensitive);
    out = search_text(out, program, case_sensitive);
    if (generic && *generic)
        out = search_text(out, generic, case_sensitive);
    for (const char *p = keywords; p && p < keywords_end; p += strlen(p) + 1) {
        if (*p)
            out = search_text(out, p, case_sensitive);
    }
    *out = L'\0';
    return fields;
}

static void free_application(struct application *app)
{
    free(app->icon_name);
    free(app->desktop_id);
    free(app->wm_class);
    free(app->icon);
    free(app->generic);
    free(app->name);
    free(app->path);
    free(app->directory);
    for (size_t i = 0; i < app->argc; ++i)
        free(app->argv[i]);
    free(app->argv);
    free(app->search);
}

static enum desktop_status build_application(const struct launcher *run,
                                             struct desktop_entry *entry,
                                             const char *desktop_path, const char *cwd,
                                             struct application *app)
{
    bool hidden = false, no_display = false, dbus_activatable = false;
    char **value = entry->value;
    if ((value[ENTRY_HIDDEN] && !parse_boolean(value[ENTRY_HIDDEN], &hidden)) || hidden ||
        (value[ENTRY_NO_DISPLAY] && !parse_boolean(value[ENTRY_NO_DISPLAY], &no_display)) ||
        no_display ||
        (value[ENTRY_TERMINAL] && !parse_boolean(value[ENTRY_TERMINAL], &app->terminal)) ||
        (app->terminal && !run->terminal.path) ||
        (value[ENTRY_DBUS] && !parse_boolean(value[ENTRY_DBUS], &dbus_activatable)) ||
        !desktop_visible(value[ENTRY_ONLY_SHOW], value[ENTRY_NOT_SHOW]))
        return DESKTOP_SKIP;

    for (size_t i = 0; i < LOCALIZED_KEYS; ++i) {
        if (entry->localized[i])
            value[i] = entry->localized[i];
    }

    char *name = value[ENTRY_NAME], *generic = value[ENTRY_GENERIC];
    char *exec = value[ENTRY_EXEC], *try_exec = value[ENTRY_TRY_EXEC];
    char *directory = value[ENTRY_PATH], *icon = value[ENTRY_ICON];
    char *keywords = value[ENTRY_KEYWORDS];
    char *keywords_end = decode_desktop_value(keywords, true);
    if ((keywords && !keywords_end) ||
        !decode_desktop_value(name, false) || !*name ||
        (generic && !decode_desktop_value(generic, false)) ||
        !decode_desktop_value(exec, false) ||
        (icon && !decode_desktop_value(icon, false)) ||
        (try_exec && (!decode_desktop_value(try_exec, false) ||
                       !try_exec_available(run, try_exec))) ||
        (directory && !decode_desktop_value(directory, false)))
        return DESKTOP_SKIP;

    if (directory && *directory) {
        struct stat st;
        if (stat(directory, &st) || !S_ISDIR(st.st_mode) ||
            faccessat(AT_FDCWD, directory, X_OK, AT_EACCESS))
            return DESKTOP_SKIP;
    }

    struct exec_arguments args = {0};
    bool exported = value[ENTRY_FLATPAK] && *value[ENTRY_FLATPAK];
    enum desktop_status status = parse_exec(exec, name, desktop_path, icon, exported, &args);
    app->argv = args.argv;
    app->argc = args.count;
    if (status != DESKTOP_OK)
        return status;

    const char *program = app->argv[0], *basename = strrchr(program, '/');
    if (strchr(program, '=') || (basename && *program != '/'))
        return DESKTOP_SKIP;
    const char *path = executable_path(run, program);
    if (!path || (*path != '/' && !cwd))
        return DESKTOP_SKIP;

    app->name = strdup(name);
    app->path = absolute_path(path, cwd);
    if (icon && *icon)
        app->icon_name = strdup(icon);
    if (generic && *generic)
        app->generic = strdup(generic);
    const char *file = strrchr(desktop_path, '/');
    file = file ? file + 1 : desktop_path;
    size_t file_length = strlen(file);
    if (file_length > 8 && strcmp(file + file_length - 8, ".desktop") == 0)
        app->desktop_id = strndup(file, file_length - 8);
    char *wm_class = value[ENTRY_WM_CLASS];
    if (wm_class && decode_desktop_value(wm_class, false) && *wm_class)
        app->wm_class = strdup(wm_class);
    app->search = desktop_search(name, basename ? basename + 1 : program,
                                 generic, keywords, keywords_end, run->config.case_sensitive);
    if (directory && *directory)
        app->directory = strdup(directory);
    return app->name && app->path && app->search &&
           (!directory || !*directory || app->directory) ? DESKTOP_OK : DESKTOP_NOMEM;
}

static enum desktop_status load_application(const struct launcher *run,
                                            const struct desktop_file *file,
                                            const struct desktop_locale *locale,
                                            const char *cwd, struct application *app)
{
    char *contents;
    enum desktop_status status = read_desktop(file->path, &contents);
    if (status == DESKTOP_OK) {
        struct desktop_entry entry = {0};
        status = parse_desktop(contents, locale, &entry)
            ? build_application(run, &entry, file->path, cwd, app) : DESKTOP_SKIP;
        free(contents);
    }
    return status;
}

static bool add_desktop_file(struct desktop_files *files, const char *path,
                             const char *relative, size_t directory)
{
    if (files->count == files->capacity) {
        size_t capacity = files->capacity ? 2 * files->capacity : 64;
        struct desktop_file *items = reallocarray(files->items, capacity, sizeof *items);
        if (!items)
            return false;
        files->items = items;
        files->capacity = capacity;
    }
    struct desktop_file file = {
        .id = strdup(relative), .path = strdup(path), .directory = directory,
    };
    if (!file.id || !file.path) {
        free(file.id);
        free(file.path);
        return false;
    }
    for (char *p = file.id; *p; ++p) {
        if (*p == '/')
            *p = '-';
    }
    files->items[files->count++] = file;
    return true;
}

static size_t data_root_length(const char *root)
{
    size_t length = strlen(root);
    while (length && root[length - 1] == '/')
        --length;
    return length;
}

static char *data_path(const char *root, const char *suffix)
{
    size_t length = data_root_length(root);
    char *path;
    return asprintf(&path, "%.*s%s", (int)length, root, suffix) < 0 ? NULL : path;
}

static bool same_data_root(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    size_t length = data_root_length(a);
    return length == data_root_length(b) && !strncmp(a, b, length);
}

static bool scan_desktops(struct desktop_files *files, const char *root,
                          const char *suffix, size_t priority)
{
    if (!root || *root != '/')
        return true;
    char *directory = data_path(root, suffix);
    if (!directory)
        return false;

    const size_t prefix = strlen(directory) + 1;
    char *roots[] = {directory, NULL};
    /* Flatpak exports can point into the installed application tree. */
    FTS *tree = fts_open(roots, FTS_LOGICAL | FTS_NOCHDIR, NULL);
    if (!tree) {
        bool ok = errno != ENOMEM;
        free(directory);
        return ok;
    }

    bool ok = true;
    while (ok) {
        errno = 0;
        FTSENT *entry = fts_read(tree);
        if (!entry) {
            ok = errno != ENOMEM;
            break;
        }
        static const char extension[] = ".desktop";
        size_t name_length = entry->fts_namelen;
        if (entry->fts_info == FTS_F && entry->fts_level > 0 && entry->fts_pathlen > prefix &&
            name_length >= sizeof extension &&
            !strcmp(entry->fts_name + name_length - (sizeof extension - 1), extension)) {
            const char *path = entry->fts_path;
            ok = add_desktop_file(files, path, path + prefix, priority);
        }
    }
    fts_close(tree);
    free(directory);
    return ok;
}

static bool collect_desktop_files(struct desktop_files *files)
{
    const char *home = getenv("HOME"), *data_home = getenv("XDG_DATA_HOME");
    if (data_home && *data_home != '/')
        data_home = NULL;
    if (!scan_desktops(files, data_home ? data_home : home,
                       data_home ? "/applications" : "/.local/share/applications", 0))
        return false;

    const char *system = getenv("XDG_DATA_DIRS");
    if (!system || !*system)
        system = "/usr/local/share:/usr/share";
    char *dirs = strdup(system);
    if (!dirs)
        return false;
    char *data_export = data_home ? data_path(data_home, "/flatpak/exports/share") : NULL;
    bool have_home = home && *home == '/';
    char *home_export = have_home ? data_path(home, "/.local/share/flatpak/exports/share") : NULL;
    const char *fallbacks[] = {data_export, home_export, "/var/lib/flatpak/exports/share"};
    bool scanned[] = {false, same_data_root(data_export, home_export), false};
    size_t priority = 1;
    bool ok = (!data_home || data_export) && (!have_home || home_export);
    char *rest = dirs, *dir;
    while (ok && (dir = strsep(&rest, ":"))) {
        if (*dir != '/')
            continue;
        for (size_t i = 0; i < sizeof fallbacks / sizeof fallbacks[0]; ++i)
            scanned[i] |= same_data_root(dir, fallbacks[i]);
        ok = scan_desktops(files, dir, "/applications", priority++);
    }
    for (size_t i = 0; ok && i < sizeof fallbacks / sizeof fallbacks[0]; ++i) {
        if (!scanned[i] && fallbacks[i])
            ok = scan_desktops(files, fallbacks[i], "/applications", priority++);
    }
    free(data_export);
    free(home_export);
    free(dirs);
    return ok;
}

static int desktop_file_order(const void *a, const void *b)
{
    const struct desktop_file *left = a, *right = b;
    int order = strcmp(left->id, right->id);
    if (order)
        return order;
    if (left->directory != right->directory)
        return (left->directory > right->directory) - (left->directory < right->directory);
    return strcmp(left->path, right->path);
}

static bool setup_terminal(struct launcher *run, const char *cwd)
{
    struct terminal *terminal = &run->terminal;
    const char *config = run->config.terminal;
    size_t length = strlen(config);
    terminal->options = malloc(length + 1);
    terminal->argv = reallocarray(NULL, length / 2 + 2, sizeof *terminal->argv);
    if (!terminal->options || !terminal->argv)
        return false;
    if (parse_arguments(config, terminal->options, terminal->argv) || !terminal->argv[0])
        return true;
    const char *path = executable_path(run, terminal->argv[0]);
    if (!path || (*path != '/' && !cwd))
        return true;

    while (terminal->argv[terminal->argc])
        ++terminal->argc;
    terminal->path = absolute_path(path, cwd);
    return terminal->path != NULL;
}

static bool add_application(struct launcher *run, struct application app)
{
    if (run->application_count == run->application_capacity) {
        size_t capacity = run->application_capacity ? 2 * run->application_capacity : 32;
        struct application *apps = reallocarray(run->applications, capacity, sizeof *apps);
        if (!apps)
            return false;
        run->applications = apps;
        run->application_capacity = capacity;
    }
    run->applications[run->application_count++] = app;
    return true;
}

static bool load_applications(struct launcher *run, struct desktop_files *files)
{
    if (!files->count)
        return true;
    qsort(files->items, files->count, sizeof *files->items, desktop_file_order);
    const char *messages = setlocale(LC_MESSAGES, "");
    char *locale_name = strdup(messages ? messages : "C");
    if (!locale_name)
        return false;
    struct desktop_locale locale = split_locale(locale_name);
    char *cwd = getcwd(NULL, 0);
    bool ok = setup_terminal(run, cwd);

    for (size_t i = 0; ok && i < files->count; ++i) {
        const struct desktop_file *file = &files->items[i];
        /* The first file claims its ID even if the entry is hidden or unusable. */
        if (i && !strcmp(file->id, files->items[i - 1].id))
            continue;
        struct application app = {0};
        enum desktop_status status = load_application(run, file, &locale, cwd, &app);
        if (status == DESKTOP_OK && add_application(run, app))
            continue;
        free_application(&app);
        ok = status == DESKTOP_SKIP;
    }
    free(cwd);
    free(locale_name);
    return ok;
}

static bool discover_applications(struct launcher *run)
{
    struct desktop_files files = {0};
    bool ok = collect_desktop_files(&files) && load_applications(run, &files);
    for (size_t i = 0; i < files.count; ++i) {
        free(files.items[i].id);
        free(files.items[i].path);
    }
    free(files.items);
    return ok;
}

static int result_order(const void *a, const void *b)
{
    const struct result *left = a, *right = b;
    int order = name_order(left->name, right->name);
    if (order)
        return order;
    if (left->preference != right->preference)
        return left->preference > right->preference ? -1 : 1;
    return (left->order > right->order) - (left->order < right->order);
}

/* Whether a desktop entry of the same name starts this command: then the
   list shows only the entry. The command still runs when typed. */
static bool launched_by_entry(const struct launcher *run, const struct command *cmd)
{
    struct stat command;
    bool known = false;
    for (size_t i = 0; i < run->application_count; ++i) {
        const struct application *app = &run->applications[i];
        if (name_order(app->name, cmd->name))
            continue;
        if (!strcmp(app->path, cmd->path))
            return true;
        if (!known && stat(cmd->path, &command) < 0)
            return false;
        known = true;
        struct stat target;
        if (stat(app->path, &target) == 0 && target.st_dev == command.st_dev && target.st_ino == command.st_ino)
            return true;
    }
    return false;
}

static bool discover_results(struct launcher *run)
{
    if (!discover_commands(run) ||
        (run->config.desktop_entries && !discover_applications(run)))
        return false;
    size_t path_count = run->config.path_commands ? run->command_count : 0;
    size_t count = path_count + run->application_count;
    if (!count)
        return true;
    run->results = calloc(count, sizeof *run->results);
    run->matches = reallocarray(NULL, count, sizeof *run->matches);
    if (!run->results || !run->matches)
        return false;
    size_t shown = 0;
    for (size_t i = 0; i < path_count; ++i) {
        const struct command *cmd = &run->commands[i];
        if (launched_by_entry(run, cmd))
            continue;
        wchar_t *fields = reallocarray(NULL, strlen(cmd->name) + 2, sizeof *fields);
        if (!fields)
            return false;
        *search_text(fields, cmd->name, run->config.case_sensitive) = L'\0';
        run->results[shown] = (struct result){
            .name = cmd->name, .search = fields, .command = cmd, .order = shown,
        };
        ++shown;
    }
    for (size_t i = 0; i < run->application_count; ++i) {
        const struct application *app = &run->applications[i];
        run->results[shown] = (struct result){
            .name = app->name, .search = app->search, .application = app,
            .order = shown,
            .preference = run->config.prefer_desktop_entries ? (app->terminal ? 1 : 2) : 0,
        };
        ++shown;
    }
    count = run->result_count = shown;
    qsort(run->results, count, sizeof *run->results, result_order);
    for (size_t i = 0; i < count; ++i)
        run->results[i].order = i;
    return true;
}

enum {
    FUZZY_ADJACENT = 24,
    FUZZY_WORD_START = 12,
    FUZZY_FIELD_START = 18,
    FUZZY_GAP_OPEN = 5,
    FUZZY_GAP_CHAR = 3,
    FUZZY_DP_QUERY = 64,
    FUZZY_DP_CELLS = 8192,
};

struct fuzzy_alignment {
    size_t start, end;
    int64_t score;
};

static int64_t higher_score(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

static int position_bonus(const wchar_t *field, size_t index)
{
    if (!index)
        return FUZZY_FIELD_START + FUZZY_WORD_START;
    return iswalnum((wint_t)field[index]) && !iswalnum((wint_t)field[index - 1])
        ? FUZZY_WORD_START : 0;
}

/* Walk from either edge. A failed left-to-right walk proves there is no match. */
static bool greedy_alignment(const wchar_t *field, size_t start, size_t end,
                             const wchar_t *query, size_t length, bool backwards,
                             struct fuzzy_alignment *alignment)
{
    size_t matched = 0, first = 0, previous = 0;
    int64_t score = 0;
    for (size_t step = 0; step < end - start; ++step) {
        size_t index = backwards ? end - 1 - step : start + step;
        size_t q = backwards ? length - 1 - matched : matched;
        if (field[index] != query[q])
            continue;
        score += position_bonus(field, index);
        if (matched) {
            size_t gap = step - previous - 1;
            score += gap ? -FUZZY_GAP_OPEN - FUZZY_GAP_CHAR * (int64_t)gap
                         : FUZZY_ADJACENT;
        } else {
            first = index;
        }
        if (++matched == length) {
            *alignment = (struct fuzzy_alignment){
                .start = backwards ? index : first,
                .end = (backwards ? first : index) + 1,
                .score = score,
            };
            return true;
        }
        previous = step;
    }
    return false;
}

/* Keep the best score for each query prefix that ends at the previous
 * character, and one that skips it. Each skipped character also adds to
 * the span penalty. Descending updates preserve the previous prefix states. */
static int64_t optimal_alignment(const wchar_t *field, size_t field_length,
                                 const wchar_t *query, size_t length, int64_t best)
{
    const int64_t unreachable = INT64_MIN / 2;
    int64_t hit[FUZZY_DP_QUERY], gap[FUZZY_DP_QUERY];
    for (size_t j = 0; j < length; ++j)
        hit[j] = gap[j] = unreachable;

    for (size_t i = 0; i < field_length; ++i) {
        size_t reachable = i + 1 < length ? i + 1 : length;
        int bonus = position_bonus(field, i);
        for (size_t count = reachable; count > 0; --count) {
            size_t j = count - 1;
            int64_t previous = hit[j];
            if (field[i] == query[j]) {
                int64_t predecessor = j ? higher_score(hit[j - 1] + FUZZY_ADJACENT,
                                                        gap[j - 1]) : 0;
                hit[j] = predecessor + bonus;
                if (count == length)
                    best = higher_score(best, hit[j]);
            } else {
                hit[j] = unreachable;
            }
            gap[j] = higher_score(gap[j], previous - FUZZY_GAP_OPEN) - FUZZY_GAP_CHAR;
        }
    }
    return best;
}

static bool fuzzy_score(const wchar_t *field, size_t field_length,
                        const wchar_t *query, size_t length, int64_t *score)
{
    struct fuzzy_alignment left;
    if (!greedy_alignment(field, 0, field_length, query, length, false, &left))
        return false;
    *score = left.score;
    if (length <= FUZZY_DP_QUERY && field_length <= FUZZY_DP_CELLS / length) {
        *score = optimal_alignment(field, field_length, query, length, *score);
        return true;
    }

    /* Large inputs still get a score with a bounded number of linear scans.
     * Tighten each greedy span from its opposite edge. */
    struct fuzzy_alignment right, compact;
    if (left.end < field_length &&
        greedy_alignment(field, 0, left.end, query, length, true, &compact))
        *score = higher_score(*score, compact.score);
    if (greedy_alignment(field, 0, field_length, query, length, true, &right)) {
        *score = higher_score(*score, right.score);
        if (right.start &&
            greedy_alignment(field, right.start, field_length, query, length, false, &compact))
            *score = higher_score(*score, compact.score);
    }
    return true;
}

static int quality_order(struct match_quality a, struct match_quality b)
{
    if (a.kind != b.kind)
        return (a.kind > b.kind) - (a.kind < b.kind);
    if (a.score != b.score)
        return (a.score < b.score) - (a.score > b.score);
    return (int)a.metadata - (int)b.metadata;
}

static struct match_quality score_result(const struct result *result, const wchar_t *query,
                                         size_t length, bool fuzzy)
{
    struct match_quality best = {.kind = MATCH_NONE};
    size_t primary_fields = result->application ? 2 : 1;
    size_t index = 0;
    const wchar_t *field = result->search;
    while (*field) {
        size_t field_length = wcslen(field);
        const wchar_t *match = field_length >= length ? wcsstr(field, query) : NULL;
        if (match) {
            struct match_quality quality = {
                .kind = match != field ? MATCH_SUBSTRING :
                        field_length == length ? MATCH_EXACT : MATCH_PREFIX,
                .metadata = index >= primary_fields,
            };
            if (quality.kind == MATCH_EXACT && !quality.metadata)
                return quality;
            if (quality_order(quality, best) < 0)
                best = quality;
        }
        field += field_length + 1;
        ++index;
    }
    if (best.kind != MATCH_NONE || !fuzzy || length < 2)
        return best;

    index = 0;
    field = result->search;
    while (*field) {
        size_t field_length = wcslen(field);
        struct match_quality quality = {.kind = MATCH_FUZZY, .metadata = index >= primary_fields};
        if (field_length >= length && fuzzy_score(field, field_length, query, length, &quality.score) &&
            quality_order(quality, best) < 0)
            best = quality;
        field += field_length + 1;
        ++index;
    }
    return best;
}

static int match_order(const struct result *a, const struct result *b)
{
    int order = quality_order(a->quality, b->quality);
    if (order)
        return order;
    if (a->preference != b->preference)
        return (a->preference < b->preference) - (a->preference > b->preference);
    return (a->order > b->order) - (a->order < b->order);
}

static void sift_matches(struct result **matches, size_t root, size_t count)
{
    struct result *item = matches[root];
    while (root < count / 2) {
        size_t child = 2 * root + 1;
        if (child + 1 < count && match_order(matches[child], matches[child + 1]) < 0)
            ++child;
        if (match_order(item, matches[child]) >= 0)
            break;
        matches[root] = matches[child];
        root = child;
    }
    matches[root] = item;
}

/* In-place heapsort keeps query-time sorting free of allocations. */
static void sort_matches(struct result **matches, size_t count)
{
    for (size_t root = count / 2; root > 0; --root)
        sift_matches(matches, root - 1, count);
    for (size_t end = count; end > 1; --end) {
        struct result *last = matches[end - 1];
        matches[end - 1] = matches[0];
        matches[0] = last;
        sift_matches(matches, 0, end - 1);
    }
}

static void filter(struct launcher *run)
{
    wchar_t query[INPUT_SIZE];
    wchar_t *end = search_text(query, run->input, run->config.case_sensitive);
    size_t length = (size_t)(end - query - 1);
    run->match_count = run->selected = run->page_start = 0;
    for (size_t i = 0; i < run->result_count; ++i) {
        struct result *result = &run->results[i];
        if (length) {
            result->quality = score_result(result, query, length, run->config.fuzzy);
            if (result->quality.kind == MATCH_NONE)
                continue;
        }
        run->matches[run->match_count++] = result;
    }
    if (length)
        sort_matches(run->matches, run->match_count);
    run->message[0] = '\0';
    run->dirty = true;
}

static void show_message(struct launcher *run, const char *text)
{
    snprintf(run->message, sizeof run->message, "%s", text);
}

/* Start path detached, as exec.run does: twice forked so callia never has
   to wait for it, in its own session, with the signals callia blocks and
   ignores put back, and standard input from /dev/null. An exec that fails
   reports its errno through a pipe closed on exec. */
static int spawn_command(const char *path, char *const argv[], const char *directory)
{
    int report[2];
    if (pipe2(report, O_CLOEXEC) < 0)
        return errno;
    /* So the app gets the focus it was started for (xdg-activation). */
    char *token = activation_token();
    pid_t pid = fork();
    if (pid < 0) {
        int error = errno;
        close(report[0]);
        close(report[1]);
        free(token);
        return error;
    }
    if (pid == 0) {
        if (token) {
            setenv("XDG_ACTIVATION_TOKEN", token, 1);
            setenv("DESKTOP_STARTUP_ID", token, 1);
        }
        close(report[0]);
        if (fork() != 0)
            _exit(0);
        setsid();
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGPIPE, SIG_DFL);
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, STDIN_FILENO);
            for (int fd = STDOUT_FILENO; fd <= STDERR_FILENO; ++fd) {
                if (isatty(fd))
                    dup2(null, fd);
            }
            if (null > STDERR_FILENO)
                close(null);
        }
        int error = 0;
        if (directory && chdir(directory) < 0)
            error = errno;
        if (!error) {
            execve(path, argv, environ);
            error = errno;
        }
        ssize_t written = write(report[1], &error, sizeof error);
        (void)written;
        _exit(127);
    }
    close(report[1]);
    free(token);
    waitpid(pid, NULL, 0);
    int error = 0;
    ssize_t got;
    do
        got = read(report[0], &error, sizeof error);
    while (got < 0 && errno == EINTR);
    close(report[0]);
    return got == (ssize_t)sizeof error ? error : 0;
}

int apps_spawn_self(char *const argv[])
{
    return spawn_command("/proc/self/exe", argv, NULL);
}

static void launch(struct launcher *run, const char *path, char *const argv[],
                   const char *directory)
{
    int error = path ? spawn_command(path, argv, directory) : ENOENT;
    if (!error) {
        run->closed = true;
    } else {
        char message[sizeof run->message];
        snprintf(message, sizeof message, "Cannot execute: %s", strerror(error));
        show_message(run, message);
    }
}

static void launch_in_terminal(struct launcher *run, const char *path, char *const command[],
                               size_t argc, const char *directory)
{
    const struct terminal *terminal = &run->terminal;
    if (!terminal->path) {
        show_message(run, "Configured terminal is unavailable");
        return;
    }
    char **argv = reallocarray(NULL, terminal->argc + argc + 1, sizeof *argv);
    if (!argv) {
        show_message(run, "Cannot allocate terminal arguments");
        return;
    }
    memcpy(argv, terminal->argv, terminal->argc * sizeof *argv);
    memcpy(argv + terminal->argc, command, (argc + 1) * sizeof *argv);
    argv[terminal->argc] = (char *)path;
    launch(run, terminal->path, argv, directory);
    free(argv);
}

static bool needs_terminal(const struct launcher *run, const char *path)
{
    struct stat executable;
    if (!path || stat(path, &executable) < 0)
        return false;
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    for (size_t i = 0; i < run->application_count; ++i) {
        const struct application *app = &run->applications[i];
        if (!app->terminal)
            continue;
        if (!strcmp(path, app->path))
            return true;
        const char *program = strrchr(app->path, '/');
        program = program ? program + 1 : app->path;
        struct stat target;
        if (!strcmp(name, program) && stat(app->path, &target) == 0 &&
            executable.st_dev == target.st_dev && executable.st_ino == target.st_ino)
            return true;
    }
    return false;
}

static void launch_command(struct launcher *run, const char *path, char *const argv[])
{
    if (!needs_terminal(run, path)) {
        launch(run, path, argv, NULL);
        return;
    }
    size_t argc = 0;
    while (argv[argc])
        ++argc;
    launch_in_terminal(run, path, argv, argc, NULL);
}

static void launch_input(struct launcher *run)
{
    char storage[INPUT_SIZE];
    char *argv[INPUT_SIZE / 2 + 1];
    const char *error = parse_arguments(run->input, storage, argv);
    if (error)
        show_message(run, error);
    else if (argv[0])
        launch_command(run, command_path(run, argv[0]), argv);
}

/* callia's part */

static struct {
    struct launcher run;
    bool loaded;
    uint64_t stamp; /* The directories' change times when it loaded. */
    char *theme;    /* The icon theme from GTK's settings, if any. */
} apps;

static void free_catalog(void)
{
    struct launcher *run = &apps.run;
    for (size_t i = 0; i < run->result_count; ++i) {
        if (run->results[i].command)
            free(run->results[i].search);
    }
    free(run->results);
    free(run->matches);
    for (size_t i = 0; i < run->command_count; ++i) {
        free(run->commands[i].name);
        free(run->commands[i].path);
    }
    free(run->commands);
    for (size_t i = 0; i < run->application_count; ++i)
        free_application(&run->applications[i]);
    free(run->applications);
    free(run->terminal.path);
    free(run->terminal.options);
    free(run->terminal.argv);
    memset(run, 0, sizeof *run);
    apps.loaded = false;
}

/* Where entries and commands come from: PATH and the applications
   directories, by their change times, to see when to load again. */
static void stamp_add(uint64_t *stamp, const char *path)
{
    struct stat st;
    if (stat(path, &st) == 0)
        *stamp = (*stamp ^ ((uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec)) *
                 1099511628211ull;
}

static void stamp_list(uint64_t *stamp, const char *list, const char *suffix, const char *fallback)
{
    char *copy = strdup(list && *list ? list : fallback);
    if (!copy)
        return;
    for (char *part = strtok(copy, ":"); part; part = strtok(NULL, ":")) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s%s", part, suffix);
        stamp_add(stamp, path);
    }
    free(copy);
}

static uint64_t catalog_stamp(void)
{
    uint64_t stamp = 14695981039346656037ull;
    stamp_list(&stamp, getenv("PATH"), "", "/usr/local/bin:/usr/bin");
    const char *data_home = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    char path[PATH_MAX];
    if (data_home && *data_home)
        snprintf(path, sizeof path, "%s/applications", data_home);
    else
        snprintf(path, sizeof path, "%s/.local/share/applications", home ? home : "");
    stamp_add(&stamp, path);
    stamp_list(&stamp, getenv("XDG_DATA_DIRS"), "/applications", "/usr/local/share:/usr/share");
    stamp_add(&stamp, "/var/lib/flatpak/exports/share/applications");
    return stamp;
}

static void icon_theme(void)
{
    free(apps.theme);
    apps.theme = NULL;
    const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char path[PATH_MAX];
    if (config && *config == '/')
        snprintf(path, sizeof path, "%s/gtk-3.0/settings.ini", config);
    else
        snprintf(path, sizeof path, "%s/.config/gtk-3.0/settings.ini", home ? home : "");
    FILE *stream = fopen(path, "r");
    if (!stream)
        return;
    char line[512];
    while (fgets(line, sizeof line, stream)) {
        char *equals = strchr(line, '=');
        if (!equals)
            continue;
        *equals = 0;
        if (strcmp(trim(line), "gtk-icon-theme-name") == 0) {
            char *value = trim(equals + 1);
            if (*value == '"')
                ++value;
            value[strcspn(value, "\"")] = 0;
            if (*value)
                apps.theme = strdup(value);
            break;
        }
    }
    fclose(stream);
}

static bool load(void)
{
    free_catalog();
    struct launcher *run = &apps.run;
    run->config = (struct config){
        .desktop_entries = true, .path_commands = true, .prefer_desktop_entries = true, .fuzzy = true,
        .terminal = "deal -e",
    };
    apps.stamp = catalog_stamp();
    icon_theme();
    apps.loaded = true;
    if (!discover_results(run)) {
        fprintf(stderr, "callia: apps: out of memory reading the applications\n");
        free_catalog();
        apps.loaded = true; /* Empty, not tried on every search. */
        return false;
    }
    return true;
}

static bool readable(const char *path)
{
    return access(path, R_OK) == 0;
}

/* The icon's file: a path, or a name looked up in the icon theme, then
   hicolor and the common themes, largest first, then pixmaps. SVG is
   drawn through librsvg, so either kind will do. */
static char *find_icon(const char *name)
{
    if (!name || !*name)
        return NULL;
    if (name[0] == '/')
        return readable(name) ? strdup(name) : NULL;
    const char *data_home = getenv("XDG_DATA_HOME"), *home = getenv("HOME"), *dirs = getenv("XDG_DATA_DIRS");
    char bases[8][PATH_MAX];
    int base_count = 0;
    if (data_home && *data_home)
        snprintf(bases[base_count++], PATH_MAX, "%s/icons", data_home);
    else if (home)
        snprintf(bases[base_count++], PATH_MAX, "%s/.local/share/icons", home);
    if (home)
        snprintf(bases[base_count++], PATH_MAX, "%s/.icons", home);
    char *copy = strdup(dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
    for (char *part = copy ? strtok(copy, ":") : NULL; part && base_count < 8; part = strtok(NULL, ":"))
        snprintf(bases[base_count++], PATH_MAX, "%s/icons", part);
    free(copy);
    const char *themes[] = {apps.theme, "hicolor", "Adwaita", "breeze", "breeze-dark"};
    static const char *const sizes[] = {"scalable", "256x256", "512x512", "128x128", "96x96", "64x64", "48x48", "32x32"};
    static const char *const breeze_sizes[] = {"48", "64", "32"};
    static const char *const extensions[] = {"svg", "png"};
    char path[PATH_MAX * 2];
    for (size_t t = 0; t < sizeof themes / sizeof *themes; ++t) {
        if (!themes[t])
            continue;
        for (int b = 0; b < base_count; ++b) {
            for (size_t s = 0; s < sizeof sizes / sizeof *sizes; ++s) {
                for (size_t e = 0; e < 2; ++e) {
                    if (snprintf(path, sizeof path, "%s/%s/%s/apps/%s.%s", bases[b], themes[t], sizes[s], name,
                                 extensions[e]) < (int)sizeof path &&
                        readable(path))
                        return strdup(path);
                }
            }
            for (size_t s = 0; s < sizeof breeze_sizes / sizeof *breeze_sizes; ++s) {
                if (snprintf(path, sizeof path, "%s/%s/apps/%s/%s.svg", bases[b], themes[t], breeze_sizes[s],
                             name) < (int)sizeof path &&
                    readable(path))
                    return strdup(path);
            }
        }
    }
    for (size_t e = 0; e < 2; ++e) {
        snprintf(path, sizeof path, "/usr/share/pixmaps/%s.%s", name, extensions[1 - e]);
        if (readable(path))
            return strdup(path);
    }
    return NULL;
}

static const char *app_icon(const struct application *app)
{
    struct application *writable = (struct application *)app;
    if (!app->icon_looked) {
        writable->icon = find_icon(app->icon_name);
        writable->icon_looked = true;
    }
    return app->icon;
}

/* Icons looked up by name, remembered: bindings ask on every build. */
static struct {
    char *name, *path; /* path NULL: none found. */
} *icon_cache;
static size_t icon_cache_count;

static const char *cached_icon(const char *name)
{
    for (size_t i = 0; i < icon_cache_count; ++i) {
        if (strcmp(icon_cache[i].name, name) == 0)
            return icon_cache[i].path;
    }
    char *path = find_icon(name);
    char *copy = strdup(name);
    void *grown = copy && icon_cache_count < 512 ? realloc(icon_cache, (icon_cache_count + 1) * sizeof *icon_cache)
                                                  : NULL;
    if (!grown) {
        /* Not remembered: answered once, then forgotten. */
        free(copy);
        static char *last;
        free(last);
        last = path;
        return last;
    }
    icon_cache = grown;
    icon_cache[icon_cache_count].name = copy;
    icon_cache[icon_cache_count].path = path;
    return icon_cache[icon_cache_count++].path;
}

void apps_stop(void)
{
    for (size_t i = 0; i < icon_cache_count; ++i) {
        free(icon_cache[i].name);
        free(icon_cache[i].path);
    }
    free(icon_cache);
    icon_cache = NULL;
    icon_cache_count = 0;
    free_catalog();
    free(apps.theme);
    apps.theme = NULL;
}

/* Lua */

static void ensure_loaded(void)
{
    if (!apps.loaded)
        load();
}

static void push_result(lua_State *L, const struct result *result)
{
    lua_createtable(L, 0, 6);
    lua_pushinteger(L, (lua_Integer)(result - apps.run.results) + 1);
    lua_setfield(L, -2, "id");
    lua_pushstring(L, result->name);
    lua_setfield(L, -2, "name");
    const struct application *app = result->application;
    if (app && app->desktop_id) {
        lua_pushstring(L, app->desktop_id);
        lua_setfield(L, -2, "desktop");
    }
    lua_pushboolean(L, app == NULL);
    lua_setfield(L, -2, "command");
    lua_pushboolean(L, app && app->terminal);
    lua_setfield(L, -2, "terminal");
    if (app) {
        lua_pushstring(L, app->generic);
        lua_setfield(L, -2, "generic");
        lua_pushstring(L, app_icon(app));
        lua_setfield(L, -2, "icon");
    }
}

/* apps.search(query[, { limit = 50, commands = (query ~= "") }]): the
   best matches, and how many there are in all. An empty query lists the
   applications alphabetically. */
static int apps_search(lua_State *L)
{
    const char *query = luaL_optstring(L, 1, "");
    lua_Integer limit = 50;
    bool commands = *query != 0;
    if (lua_istable(L, 2)) {
        if (lua_getfield(L, 2, "limit") != LUA_TNIL)
            limit = luaL_checkinteger(L, -1);
        lua_pop(L, 1);
        if (lua_getfield(L, 2, "commands") != LUA_TNIL)
            commands = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }
    if (limit < 0)
        limit = 0;
    script_reads(L, WATCH_APPS);
    ensure_loaded();
    struct launcher *run = &apps.run;
    snprintf(run->input, sizeof run->input, "%s", query);
    if (run->result_count)
        filter(run);
    lua_createtable(L, (int)(limit < 64 ? limit : 64), 0);
    lua_Integer shown = 0, total = 0;
    for (size_t i = 0; i < run->match_count; ++i) {
        const struct result *result = run->matches[i];
        if (!commands && result->command)
            continue;
        ++total;
        if (shown < limit) {
            push_result(L, result);
            lua_rawseti(L, -2, ++shown);
        }
    }
    lua_pushinteger(L, total);
    return 2;
}

static const struct result *result_at(lua_State *L, int index)
{
    lua_Integer id = luaL_checkinteger(L, index);
    ensure_loaded();
    if (id < 1 || (size_t)id > apps.run.result_count)
        return NULL;
    return &apps.run.results[id - 1];
}

/* After a launch: true, or false and why. */
static int launched(lua_State *L)
{
    struct launcher *run = &apps.run;
    if (run->closed) {
        lua_pushboolean(L, true);
        return 1;
    }
    lua_pushboolean(L, false);
    lua_pushstring(L, run->message[0] ? run->message : "Cannot start it");
    return 2;
}

static const struct application *application_named(const char *desktop);

/* apps.launch(id): start what search gave as id, or the application with
   this desktop ID ("firefox", "org.gnome.Nautilus"). */
static int apps_launch(lua_State *L)
{
    script_no_binding(L, "apps.launch()");
    struct launcher *run = &apps.run;
    run->closed = false;
    run->message[0] = 0;
    if (lua_type(L, 1) == LUA_TSTRING) {
        ensure_loaded();
        const struct application *app = application_named(lua_tostring(L, 1));
        if (!app)
            snprintf(run->message, sizeof run->message, "No such application");
        else if (app->terminal)
            launch_in_terminal(run, app->path, app->argv, app->argc, app->directory);
        else
            launch(run, app->path, app->argv, app->directory);
        return launched(L);
    }
    const struct result *result = result_at(L, 1);
    if (!result) {
        snprintf(run->message, sizeof run->message, "No such application");
        return launched(L);
    }
    const struct application *app = result->application;
    if (!app) {
        const struct command *cmd = result->command;
        char *argv[] = {cmd->name, NULL};
        launch_command(run, cmd->path, argv);
    } else if (app->terminal) {
        launch_in_terminal(run, app->path, app->argv, app->argc, app->directory);
    } else {
        launch(run, app->path, app->argv, app->directory);
    }
    return launched(L);
}

/* apps.run(line): a command line, split as run's Shift+Enter does (quotes
   and backslashes, no shell), found on PATH, in the terminal when its
   desktop entry says so. */
static int apps_run(lua_State *L)
{
    script_no_binding(L, "apps.run()");
    const char *line = luaL_checkstring(L, 1);
    ensure_loaded();
    struct launcher *run = &apps.run;
    run->closed = false;
    run->message[0] = 0;
    snprintf(run->input, sizeof run->input, "%s", line);
    launch_input(run);
    if (!run->closed && !run->message[0])
        snprintf(run->message, sizeof run->message, "Nothing to run");
    return launched(L);
}

/* apps.refresh(): load again if an applications directory or one on PATH
   changed since; components call it as they open. */
static int apps_refresh(lua_State *L)
{
    script_no_binding(L, "apps.refresh()");
    if (!apps.loaded || catalog_stamp() != apps.stamp) {
        load();
        services_changed(WATCH_APPS);
    }
    return 0;
}

/* The application a window's app ID names: by its desktop file (an ID
   like org.gnome.Nautilus, or its last part), StartupWMClass, program or
   name, case ignored. */
static const struct application *application_for(const char *app_id)
{
    if (!app_id || !*app_id)
        return NULL;
    const char *dot = strrchr(app_id, '.');
    const char *short_id = dot && dot[1] ? dot + 1 : NULL;
    const struct application *weak = NULL;
    for (size_t i = 0; i < apps.run.application_count; ++i) {
        const struct application *app = &apps.run.applications[i];
        if ((app->desktop_id && strcasecmp(app->desktop_id, app_id) == 0) ||
            (app->wm_class && strcasecmp(app->wm_class, app_id) == 0))
            return app;
        const char *program = strrchr(app->path, '/');
        program = program ? program + 1 : app->path;
        if (!weak && (strcasecmp(program, app_id) == 0 || strcasecmp(app->name, app_id) == 0 ||
                      (short_id && app->desktop_id && strcasecmp(app->desktop_id, short_id) == 0)))
            weak = app;
    }
    return weak;
}

/* The application with this desktop ID, case ignored; NULL for none. */
static const struct application *application_named(const char *desktop)
{
    for (size_t i = 0; desktop && i < apps.run.application_count; ++i) {
        const struct application *app = &apps.run.applications[i];
        if (app->desktop_id && strcasecmp(app->desktop_id, desktop) == 0)
            return app;
    }
    return NULL;
}

/* apps.app(desktop): { desktop, name, generic, icon } for the application
   with this desktop ID, or nil. */
static int apps_app(lua_State *L)
{
    const char *desktop = luaL_checkstring(L, 1);
    ensure_loaded();
    script_reads(L, WATCH_APPS);
    const struct application *app = application_named(desktop);
    if (!app) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 4);
    lua_pushstring(L, app->desktop_id);
    lua_setfield(L, -2, "desktop");
    lua_pushstring(L, app->name);
    lua_setfield(L, -2, "name");
    if (app->generic) {
        lua_pushstring(L, app->generic);
        lua_setfield(L, -2, "generic");
    }
    const char *icon = app_icon(app);
    if (icon) {
        lua_pushstring(L, icon);
        lua_setfield(L, -2, "icon");
    }
    return 1;
}

/* apps.for_window(app_id): { name, icon, desktop } for a window, from the
   application it belongs to, or the icon theme's icon of that name; nil
   for nothing known. */
static int apps_for_window(lua_State *L)
{
    const char *app_id = luaL_checkstring(L, 1);
    ensure_loaded();
    const struct application *app = application_for(app_id);
    const char *icon = app ? app_icon(app) : NULL;
    if (!icon && *app_id) {
        char lower[256];
        size_t i = 0;
        for (; app_id[i] && i < sizeof lower - 1; ++i)
            lower[i] = (char)tolower((unsigned char)app_id[i]);
        lower[i] = 0;
        icon = cached_icon(app_id);
        if (!icon)
            icon = cached_icon(lower);
    }
    if (!app && !icon) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 3);
    lua_pushstring(L, app ? app->name : app_id);
    lua_setfield(L, -2, "name");
    if (app && app->desktop_id) {
        lua_pushstring(L, app->desktop_id);
        lua_setfield(L, -2, "desktop");
    }
    if (icon) {
        lua_pushstring(L, icon);
        lua_setfield(L, -2, "icon");
    }
    return 1;
}

/* apps.icon(name): an icon theme name's file, or nil. */
static int apps_icon(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    ensure_loaded(); /* For the icon theme. */
    const char *path = cached_icon(name);
    if (path)
        lua_pushstring(L, path);
    else
        lua_pushnil(L);
    return 1;
}

void apps_lua(lua_State *L)
{
    lua_newtable(L);
    lua_pushcfunction(L, apps_search);
    lua_setfield(L, -2, "search");
    lua_pushcfunction(L, apps_launch);
    lua_setfield(L, -2, "launch");
    lua_pushcfunction(L, apps_run);
    lua_setfield(L, -2, "run");
    lua_pushcfunction(L, apps_refresh);
    lua_setfield(L, -2, "refresh");
    lua_pushcfunction(L, apps_for_window);
    lua_setfield(L, -2, "for_window");
    lua_pushcfunction(L, apps_app);
    lua_setfield(L, -2, "app");
    lua_pushcfunction(L, apps_icon);
    lua_setfield(L, -2, "icon");
    lua_setglobal(L, "apps");
}
