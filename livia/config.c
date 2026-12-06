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

/* "mod+shift+q": modifiers, then one key by its xkb name, case ignored; or
   one modifier alone, "super", for a tap. */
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
    /* One modifier alone ("super") is tapped: pressed and let go with
       nothing else between. */
    if (ok && *sym == XKB_KEY_NoSymbol && (!*mods || (*mods & (*mods - 1)))) {
        report(parse, line, "'%s' has no key, and only one modifier can be tapped alone", text);
        ok = false;
    }
    free(copy);
    return ok;
}

static const struct {
    const char *name;
    enum action action;
    enum { NONE, COMMAND, TAG, DIRECTION, PERCENT, STEP } argument;
} actions[] = {
    {"spawn", ACTION_SPAWN, COMMAND},       {"close", ACTION_CLOSE, NONE},
    {"quit", ACTION_QUIT, NONE},            {"view", ACTION_VIEW, TAG},
    {"tag", ACTION_TAG, TAG},               {"focus", ACTION_FOCUS, DIRECTION},
    {"swap", ACTION_SWAP, DIRECTION},       {"fullscreen", ACTION_FULLSCREEN, NONE},
    {"maximize", ACTION_MAXIMIZE, NONE},    {"always-on-top", ACTION_ON_TOP, NONE},
    {"sticky", ACTION_STICKY, NONE},        {"brightness", ACTION_BRIGHTNESS, PERCENT},
    {"snap", ACTION_SNAP, DIRECTION},       {"minimize", ACTION_MINIMIZE, NONE},
    {"restore", ACTION_RESTORE, NONE},      {"toggle-mode", ACTION_TOGGLE_MODE, NONE},
    {"toggle-floating", ACTION_TOGGLE_FLOATING, NONE},
    {"gaps", ACTION_GAPS, STEP},            {"toggle-gaps", ACTION_TOGGLE_GAPS, NONE},
    {"toggle-split", ACTION_TOGGLE_SPLIT, NONE},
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
    case STEP:
        number = strtol(argument, &end, 10);
        if (end == argument || *end || number == 0 || number < -100 || number > 100) {
            report(parse, line, "'%s' needs a step, like +1 or -1", actions[i].name);
            return false;
        }
        binding->argument = (int)number;
        return true;
    }
    return false;
}

static bool parse_number(struct parse *parse, const char *value, int line, int max, int *out)
{
    char *end;
    long number = strtol(value, &end, 10);
    if (end == value || *end || number < 0 || number > max) {
        report(parse, line, "'%s' isn't a number of pixels", value);
        return false;
    }
    *out = (int)number;
    return true;
}

static bool parse_bool(struct parse *parse, const char *value, int line, bool *out)
{
    if (strcasecmp(value, "true") == 0 || strcasecmp(value, "yes") == 0)
        *out = true;
    else if (strcasecmp(value, "false") == 0 || strcasecmp(value, "no") == 0)
        *out = false;
    else {
        report(parse, line, "'%s' is neither true nor false", value);
        return false;
    }
    return true;
}

/* [mode], [gaps], [appearance] and [rule]: everything but the keys. */
static void parse_setting(struct parse *parse, const char *section, const char *key, const char *value, int line)
{
    struct config *config = &parse->config;
    if (strcmp(section, "mode") == 0 && strcmp(key, "default") == 0) {
        if (strcmp(value, "tiling") == 0 || strcmp(value, "floating") == 0)
            config->tiling = strcmp(value, "tiling") == 0;
        else
            report(parse, line, "the mode is floating or tiling, not '%s'", value);
    } else if (strcmp(section, "gaps") == 0 && strcmp(key, "inner") == 0) {
        parse_number(parse, value, line, 200, &config->gap_inner);
    } else if (strcmp(section, "gaps") == 0 && strcmp(key, "outer") == 0) {
        parse_number(parse, value, line, 200, &config->gap_outer);
    } else if (strcmp(section, "appearance") == 0 && strcmp(key, "border_width") == 0) {
        parse_number(parse, value, line, 20, &config->border_width);
    } else if (strcmp(section, "rule") == 0 && strcmp(key, "app_id") == 0) {
        /* app_id starts a rule (desk's reader doesn't say where a section
           begins, so one [rule] can't be told from the next). */
        struct rule *grown = realloc(config->rules, (config->rule_count + 1) * sizeof *grown);
        if (!grown)
            return;
        config->rules = grown;
        config->rules[config->rule_count++] = (struct rule){.app_id = strdup(value)};
    } else if (strcmp(section, "rule") == 0 && strcmp(key, "floating") == 0) {
        if (config->rule_count)
            parse_bool(parse, value, line, &config->rules[config->rule_count - 1].floating);
        else
            report(parse, line, "%s", "a rule starts with its app_id");
    } else {
        report(parse, line, "unknown setting '%s'", key);
    }
}

static void config_free(struct config *config);

static void parse_line(void *data, const char *section, const char *key, const char *value, int line)
{
    struct parse *parse = data;
    if (!key) {
        report(parse, line, "%s", "not a key = value line");
        return;
    }
    static const char *const sections[] = {"mode", "gaps", "appearance", "rule"};
    for (size_t i = 0; i < sizeof sections / sizeof *sections; ++i) {
        if (strcmp(section, sections[i]) == 0) {
            parse_setting(parse, section, key, value, line);
            return;
        }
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
    for (size_t i = 0; i < config->rule_count; ++i)
        free(config->rules[i].app_id);
    free(config->rules);
    *config = (struct config){0};
}

/* Read the file into livia.config. A file that can't be read keeps the
   bindings there were; one with mistakes keeps every line that's right. */
static void config_load(void)
{
    const char *slash = strrchr(livia.config_path, '/');
    struct parse parse = {.name = slash ? slash + 1 : livia.config_path,
                          .config = {.gap_inner = 8, .gap_outer = 8, .border_width = 2}};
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
    window_layout(); /* Gaps and borders apply at once. */
}

/* Whether a rule makes windows of this app ID float in tiling mode. */
bool config_floats(const char *app_id)
{
    for (size_t i = 0; app_id && i < livia.config.rule_count; ++i) {
        const struct rule *rule = &livia.config.rules[i];
        if (rule->app_id && strcmp(rule->app_id, app_id) == 0 && rule->floating)
            return true;
    }
    return false;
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
