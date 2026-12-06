/* livia.conf: written with the defaults on first start, read again on save. */
#define _GNU_SOURCE
#include "livia.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wlr/types/wlr_keyboard.h>

#include "desk.h"

static const unsigned char default_config[] = {
#include "default-config.h"
};

#define MOD_PLACEHOLDER (1u << 31) /* "mod" in a key, until the file says what it is. */

static DeskWatch watch;

struct parse {
    struct config config;
    uint32_t mod; /* 0 until [keys] mod = ... */
    const char *name; /* The file's name, for messages. */
};

static void report(const struct parse *parse, int line, const char *format, const char *detail)
{
    fprintf(stderr, "livia: %s:%d: ", parse->name, line);
    fprintf(stderr, format, detail);
    fputc('\n', stderr);
}

static bool parse_modifier(const char *name, uint32_t *mod)
{
    static const struct {
        const char *name;
        uint32_t mod;
    } names[] = {
        {"mod", MOD_PLACEHOLDER}, {"super", WLR_MODIFIER_LOGO}, {"logo", WLR_MODIFIER_LOGO},
        {"shift", WLR_MODIFIER_SHIFT}, {"ctrl", WLR_MODIFIER_CTRL}, {"control", WLR_MODIFIER_CTRL},
        {"alt", WLR_MODIFIER_ALT},
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i) {
        if (strcasecmp(name, names[i].name) == 0) {
            *mod = names[i].mod;
            return true;
        }
    }
    return false;
}

/* "mod+shift+q": modifiers, then one key by its xkb name, case ignored. */
static bool parse_keys(struct parse *parse, const char *text, int line, uint32_t *mods, xkb_keysym_t *sym)
{
    char *copy = strdup(text), *save = NULL;
    if (!copy)
        return false;
    *mods = 0;
    *sym = XKB_KEY_NoSymbol;
    bool ok = true;
    for (char *part = strtok_r(copy, "+", &save); part && ok; part = strtok_r(NULL, "+", &save)) {
        if (*sym != XKB_KEY_NoSymbol) {
            report(parse, line, "'%s' after the key: modifiers go first", part);
            ok = false;
            break;
        }
        uint32_t mod;
        if (parse_modifier(part, &mod)) {
            *mods |= mod;
            continue;
        }
        *sym = xkb_keysym_from_name(part, XKB_KEYSYM_CASE_INSENSITIVE);
        if (*sym == XKB_KEY_NoSymbol) {
            report(parse, line, "no key is called '%s'", part);
            ok = false;
        }
    }
    if (ok && *sym == XKB_KEY_NoSymbol) {
        report(parse, line, "'%s' has no key, only modifiers", text);
        ok = false;
    }
    free(copy);
    return ok;
}

static const struct {
    const char *name;
    enum action action;
    enum { NONE, COMMAND, TAG, DIRECTION, PERCENT } argument;
} actions[] = {
    {"spawn", ACTION_SPAWN, COMMAND},       {"close", ACTION_CLOSE, NONE},
    {"quit", ACTION_QUIT, NONE},            {"view", ACTION_VIEW, TAG},
    {"tag", ACTION_TAG, TAG},               {"focus", ACTION_FOCUS, DIRECTION},
    {"swap", ACTION_SWAP, DIRECTION},       {"fullscreen", ACTION_FULLSCREEN, NONE},
    {"maximize", ACTION_MAXIMIZE, NONE},    {"always-on-top", ACTION_ON_TOP, NONE},
    {"sticky", ACTION_STICKY, NONE},        {"brightness", ACTION_BRIGHTNESS, PERCENT},
    {"snap", ACTION_SNAP, DIRECTION},       {"minimize", ACTION_MINIMIZE, NONE},
    {"restore", ACTION_RESTORE, NONE},
};

/* "spawn deal", "view 2", "focus left", "brightness -5", "close". */
static bool parse_action(struct parse *parse, const char *value, int line, struct binding *binding)
{
    size_t length = strcspn(value, " \t");
    const char *argument = value + length;
    argument += strspn(argument, " \t");
    size_t i = 0;
    while (i < sizeof actions / sizeof *actions &&
           (strlen(actions[i].name) != length || strncmp(value, actions[i].name, length) != 0))
        ++i;
    if (i == sizeof actions / sizeof *actions) {
        report(parse, line, "unknown action '%s'", value);
        return false;
    }
    binding->action = actions[i].action;
    char *end;
    long number;
    switch (actions[i].argument) {
    case NONE:
        if (*argument) {
            report(parse, line, "'%s' takes nothing after it", actions[i].name);
            return false;
        }
        return true;
    case COMMAND:
        if (!*argument) {
            report(parse, line, "%s", "spawn needs a command");
            return false;
        }
        return (binding->command = strdup(argument)) != NULL;
    case TAG:
        number = strtol(argument, &end, 10);
        if (end == argument || *end || number < 1 || number > TAG_COUNT) {
            report(parse, line, "'%s' needs a tag from 1 to 9", actions[i].name);
            return false;
        }
        binding->argument = (int)number - 1;
        return true;
    case DIRECTION: {
        static const char *const names[] = {"left", "right", "up", "down"};
        for (int d = 0; d < 4; ++d) {
            if (strcmp(argument, names[d]) == 0) {
                binding->argument = d;
                return true;
            }
        }
        report(parse, line, "'%s' needs left, right, up or down", actions[i].name);
        return false;
    }
    case PERCENT:
        number = strtol(argument, &end, 10);
        if (end == argument || *end || number == 0 || number < -100 || number > 100) {
            report(parse, line, "%s", "brightness needs a step in percent, like +5 or -5");
            return false;
        }
        binding->argument = (int)number;
        return true;
    }
    return false;
}

static void parse_line(void *data, const char *section, const char *key, const char *value, int line)
{
    struct parse *parse = data;
    if (!key) {
        report(parse, line, "%s", "not a key = value line");
        return;
    }
    if (strcmp(section, "keys") != 0) {
        report(parse, line, "unknown section [%s]", section);
        return;
    }
    if (strcasecmp(key, "mod") == 0) {
        uint32_t mod;
        if (parse_modifier(value, &mod) && mod != MOD_PLACEHOLDER)
            parse->mod = mod;
        else
            report(parse, line, "mod is super, alt, ctrl or shift, not '%s'", value);
        return;
    }
    struct binding binding = {0};
    if (!parse_keys(parse, key, line, &binding.mods, &binding.sym) ||
        !parse_action(parse, value, line, &binding))
        return;
    struct binding *grown = realloc(parse->config.bindings, (parse->config.count + 1) * sizeof *grown);
    if (!grown) {
        free(binding.command);
        return;
    }
    parse->config.bindings = grown;
    parse->config.bindings[parse->config.count++] = binding;
}

static void config_free(struct config *config)
{
    for (size_t i = 0; i < config->count; ++i)
        free(config->bindings[i].command);
    free(config->bindings);
    *config = (struct config){0};
}

/* Read the file into livia.config. A file that can't be read keeps the
   bindings there were; one with mistakes keeps every line that's right. */
static void config_load(void)
{
    const char *slash = strrchr(livia.config_path, '/');
    struct parse parse = {.name = slash ? slash + 1 : livia.config_path};
    int error = desk_ini_load(livia.config_path, parse_line, &parse);
    if (error) {
        fprintf(stderr, "livia: can't read %s: %s; the keys stay as they were\n", livia.config_path,
                strerror(error));
        config_free(&parse.config);
        return;
    }
    uint32_t mod = parse.mod ? parse.mod : livia.nested ? WLR_MODIFIER_ALT : WLR_MODIFIER_LOGO;
    for (size_t i = 0; i < parse.config.count; ++i) {
        struct binding *binding = &parse.config.bindings[i];
        if (binding->mods & MOD_PLACEHOLDER)
            binding->mods = (binding->mods & ~MOD_PLACEHOLDER) | mod;
    }
    parse.config.mod = mod;
    config_free(&livia.config);
    livia.config = parse.config;
}

static int watch_ready(int fd, uint32_t mask, void *data);

/* The watch may open a new fd when the directory it watches moves. */
static void watch_register(void)
{
    if (livia.watch_source && livia.watch_fd == watch.fd)
        return;
    if (livia.watch_source)
        wl_event_source_remove(livia.watch_source);
    livia.watch_source = NULL;
    livia.watch_fd = watch.fd;
    if (watch.fd >= 0)
        livia.watch_source = wl_event_loop_add_fd(livia.loop, watch.fd, WL_EVENT_READABLE, watch_ready, NULL);
}

static int watch_ready(int fd, uint32_t mask, void *data)
{
    short revents = (short)((mask & WL_EVENT_READABLE ? POLLIN : 0) | (mask & WL_EVENT_HANGUP ? POLLHUP : 0) |
                            (mask & WL_EVENT_ERROR ? POLLERR : 0));
    if (desk_watch_changed(&watch, revents))
        config_load();
    watch_register();
    return 0;
}

bool config_setup(const char *path)
{
    livia.config_path = path ? strdup(path) : desk_config_path("livia");
    if (!livia.config_path) {
        fprintf(stderr, "livia: neither XDG_CONFIG_HOME nor HOME is set\n");
        return false;
    }
    int error = desk_write_default(livia.config_path, default_config, sizeof default_config);
    if (error == 0)
        fprintf(stderr, "livia: wrote %s\n", livia.config_path);
    else if (error != EEXIST)
        fprintf(stderr, "livia: can't write %s: %s\n", livia.config_path, strerror(error));
    config_load();
    if (desk_watch_open(&watch, livia.config_path))
        watch_register();
    else
        fprintf(stderr, "livia: can't watch %s; saving it won't apply until livia starts again\n",
                livia.config_path);
    return true;
}

void config_finish(void)
{
    if (livia.watch_source)
        wl_event_source_remove(livia.watch_source);
    livia.watch_source = NULL;
    desk_watch_close(&watch);
    config_free(&livia.config);
    free(livia.config_path);
    livia.config_path = NULL;
}

const struct binding *config_binding(uint32_t mods, xkb_keysym_t sym)
{
    for (size_t i = 0; i < livia.config.count; ++i) {
        const struct binding *binding = &livia.config.bindings[i];
        if (binding->mods == mods && binding->sym == sym)
            return binding;
    }
    return NULL;
}
