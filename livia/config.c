/* livia.conf: written with the defaults on first start, read again on save. */
#define _GNU_SOURCE
#include "livia.h"

#include <errno.h>
#include <fnmatch.h>
#include <libinput.h>
#include <poll.h>
#include <stddef.h>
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

static DeskWatch watch = {.fd = -1};

/* A binding of the last config's, kept for a line with a mistake. */
struct kept {
    size_t index; /* In old->bindings. */
    int line;
    bool by_action; /* Found by its action, the line's keys being wrong. */
};

struct parse {
    struct config config;
    const struct config *old; /* The last good settings: the defaults at first. */
    uint32_t mod; /* 0 until [keys] mod = ... */
    const char *name; /* The file's name, for messages. */
    int *headers; /* Every [section] line. */
    size_t header_count, header;
    int section_line; /* The [section] line the current line comes after. */
    int rule_line, monitor_line; /* The [rule] and [monitor] the last rule and monitor began at. */
    struct kept *kept;
    size_t kept_count;
    bool quiet; /* Parsing again what was already reported. */
};

static void report(const struct parse *parse, int line, const char *format, const char *detail)
{
    if (parse->quiet)
        return;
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
    {"toggle-split", ACTION_TOGGLE_SPLIT, NONE}, {"overview", ACTION_OVERVIEW, NONE},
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

static bool parse_int(struct parse *parse, const char *value, int line, int min, int max, int *out,
                      const char *what)
{
    char *end;
    errno = 0;
    long number = strtol(value, &end, 10);
    if (end == value || *end || errno || number < min || number > max) {
        char message[128];
        snprintf(message, sizeof message, "'%%s' isn't %s from %d to %d", what, min, max);
        report(parse, line, message, value);
        return false;
    }
    *out = (int)number;
    return true;
}

static bool parse_number(struct parse *parse, const char *value, int line, int max, int *out)
{
    return parse_int(parse, value, line, 0, max, out, "a number of pixels");
}

static bool parse_bool(struct parse *parse, const char *value, int line, bool *out)
{
    if (!desk_parse_bool(value, out)) {
        report(parse, line, "'%s' is neither true nor false", value);
        return false;
    }
    return true;
}

/* A rule's or a monitor's true or false, which may be left alone. */
static void parse_tristate(struct parse *parse, const char *value, int line, int *out)
{
    bool b;
    if (parse_bool(parse, value, line, &b))
        *out = b;
}

/* "1280x720", "1280x720@60", "1280x720@59.94": the refresh in mHz. */
static bool parse_size(struct parse *parse, const char *value, int line, int *width, int *height, int *refresh)
{
    char *end;
    long w = strtol(value, &end, 10), h = 0;
    double hz = 0;
    bool ok = end != value && (*end == 'x' || *end == 'X');
    if (ok) {
        const char *rest = end + 1;
        h = strtol(rest, &end, 10);
        ok = end != rest;
    }
    if (ok && *end == '@' && refresh) {
        const char *rest = end + 1;
        hz = strtod(rest, &end);
        ok = end != rest && hz > 0 && hz < 1000;
        if (ok && strcmp(end, "Hz") == 0)
            end += 2;
    }
    if (!ok || *end || w < 1 || h < 1 || w > 16384 || h > 16384) {
        report(parse, line, refresh ? "'%s' isn't a size like 1920x1080 or 1920x1080@60"
                                    : "'%s' isn't a size like 800x600",
               value);
        return false;
    }
    *width = (int)w, *height = (int)h;
    if (refresh)
        *refresh = (int)(hz * 1000 + 0.5);
    return true;
}

/* "100,50" */
static bool parse_point(struct parse *parse, const char *value, int line, int *x, int *y)
{
    char *end;
    long px = strtol(value, &end, 10), py = 0;
    bool ok = end != value && *end == ',';
    if (ok) {
        const char *rest = end + 1;
        while (*rest == ' ')
            ++rest;
        py = strtol(rest, &end, 10);
        ok = end != rest && !*end;
    }
    if (!ok || px < -32768 || px > 32767 || py < -32768 || py > 32767) {
        report(parse, line, "'%s' isn't a position like 100,50", value);
        return false;
    }
    *x = (int)px, *y = (int)py;
    return true;
}

/* One of names, by its index; false and a report otherwise. */
static bool parse_choice(struct parse *parse, const char *value, int line, const char *const *names,
                         const int *values, size_t count, int *out, const char *message)
{
    for (size_t i = 0; i < count; ++i) {
        if (strcasecmp(value, names[i]) == 0) {
            *out = values[i];
            return true;
        }
    }
    report(parse, line, message, value);
    return false;
}

static char *dup_or_null(const char *value)
{
    return *value ? strdup(value) : NULL;
}

/* [rule]: the section a line is in counts, not its keys, so each [rule]
   is one rule. */
static void parse_rule(struct parse *parse, const char *key, const char *value, int line)
{
    struct config *config = &parse->config;
    if (parse->section_line != parse->rule_line) {
        struct rule *grown = realloc(config->rules, (config->rule_count + 1) * sizeof *grown);
        if (!grown)
            return;
        config->rules = grown;
        config->rules[config->rule_count++] = (struct rule){
            .floating = UNSET, .on_top = UNSET, .sticky = UNSET, .title_bar = UNSET,
            .x = UNSET, .y = UNSET, .tag = UNSET};
        parse->rule_line = parse->section_line;
    }
    struct rule *rule = &config->rules[config->rule_count - 1];
    if (strcmp(key, "app_id") == 0) {
        free(rule->app_id);
        rule->app_id = dup_or_null(value);
    } else if (strcmp(key, "title") == 0) {
        free(rule->title);
        rule->title = dup_or_null(value);
    } else if (strcmp(key, "floating") == 0) {
        parse_tristate(parse, value, line, &rule->floating);
    } else if (strcmp(key, "always_on_top") == 0) {
        parse_tristate(parse, value, line, &rule->on_top);
    } else if (strcmp(key, "sticky") == 0) {
        parse_tristate(parse, value, line, &rule->sticky);
    } else if (strcmp(key, "title_bar") == 0) {
        parse_tristate(parse, value, line, &rule->title_bar);
    } else if (strcmp(key, "size") == 0) {
        parse_size(parse, value, line, &rule->width, &rule->height, NULL);
    } else if (strcmp(key, "position") == 0) {
        if (strcasecmp(value, "center") == 0 || strcasecmp(value, "centre") == 0)
            rule->centred = true, rule->x = rule->y = UNSET;
        else if (parse_point(parse, value, line, &rule->x, &rule->y))
            rule->centred = false;
    } else if (strcmp(key, "tag") == 0) {
        int tag;
        if (parse_int(parse, value, line, 1, TAG_COUNT, &tag, "a tag"))
            rule->tag = tag - 1;
    } else if (strcmp(key, "monitor") == 0) {
        free(rule->monitor);
        rule->monitor = dup_or_null(value);
    } else {
        report(parse, line, "unknown rule setting '%s'", key);
    }
}

static void parse_monitor(struct parse *parse, const char *key, const char *value, int line)
{
    struct config *config = &parse->config;
    if (parse->section_line != parse->monitor_line) {
        struct monitor_rule *grown = realloc(config->monitors, (config->monitor_count + 1) * sizeof *grown);
        if (!grown)
            return;
        config->monitors = grown;
        config->monitors[config->monitor_count++] =
            (struct monitor_rule){.enabled = UNSET, .x = UNSET, .y = UNSET, .transform = UNSET};
        parse->monitor_line = parse->section_line;
    }
    struct monitor_rule *monitor = &config->monitors[config->monitor_count - 1];
    if (strcmp(key, "name") == 0) {
        free(monitor->name);
        monitor->name = dup_or_null(value);
    } else if (strcmp(key, "enabled") == 0) {
        parse_tristate(parse, value, line, &monitor->enabled);
    } else if (strcmp(key, "scale") == 0) {
        char *end;
        double scale = strtod(value, &end);
        if (end == value || *end || scale < 0.25 || scale > 10)
            report(parse, line, "'%s' isn't a scale from 0.25 to 10", value);
        else
            monitor->scale = (float)scale;
    } else if (strcmp(key, "mode") == 0) {
        parse_size(parse, value, line, &monitor->width, &monitor->height, &monitor->refresh);
    } else if (strcmp(key, "position") == 0) {
        parse_point(parse, value, line, &monitor->x, &monitor->y);
    } else if (strcmp(key, "transform") == 0) {
        static const char *const names[] = {"normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180",
                                            "flipped-270"};
        static const int values[] = {0, 1, 2, 3, 4, 5, 6, 7};
        parse_choice(parse, value, line, names, values, 8, &monitor->transform,
                     "the transform is normal, 90, 180, 270 or flipped, flipped-90..., not '%s'");
    } else {
        report(parse, line, "unknown monitor setting '%s'", key);
    }
}

static void parse_input(struct parse *parse, const char *key, const char *value, int line)
{
    struct input_config *input = &parse->config.input;
    const struct input_config *old = &parse->old->input;
    static const struct {
        const char *key;
        size_t offset;
    } flags[] = {
        {"tap_to_click", offsetof(struct input_config, tap_to_click)},
        {"tap_and_drag", offsetof(struct input_config, tap_and_drag)},
        {"drag_lock", offsetof(struct input_config, drag_lock)},
        {"natural_scrolling", offsetof(struct input_config, natural_scrolling)},
        {"disable_while_typing", offsetof(struct input_config, disable_while_typing)},
        {"left_handed", offsetof(struct input_config, left_handed)},
        {"middle_button_emulation", offsetof(struct input_config, middle_emulation)},
    };
    for (size_t i = 0; i < sizeof flags / sizeof *flags; ++i) {
        if (strcmp(key, flags[i].key) == 0) {
            bool *flag = (bool *)((char *)input + flags[i].offset);
            if (!parse_bool(parse, value, line, flag))
                *flag = *(const bool *)((const char *)old + flags[i].offset);
            return;
        }
    }
    if (strcmp(key, "pointer_speed") == 0) {
        char *end;
        double speed = strtod(value, &end);
        if (end == value || *end || speed < -1 || speed > 1) {
            report(parse, line, "'%s' isn't a speed from -1 to 1", value);
            input->pointer_speed = old->pointer_speed;
        } else {
            input->pointer_speed = speed;
        }
    } else if (strcmp(key, "accel") == 0) {
        static const char *const names[] = {"adaptive", "flat"};
        static const int values[] = {LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE, LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT};
        if (!parse_choice(parse, value, line, names, values, 2, &input->accel, "accel is adaptive or flat, not '%s'"))
            input->accel = old->accel;
    } else if (strcmp(key, "scroll_method") == 0) {
        static const char *const names[] = {"two_finger", "edge", "button", "none"};
        static const int values[] = {LIBINPUT_CONFIG_SCROLL_2FG, LIBINPUT_CONFIG_SCROLL_EDGE,
                                     LIBINPUT_CONFIG_SCROLL_ON_BUTTON_DOWN, LIBINPUT_CONFIG_SCROLL_NO_SCROLL};
        if (!parse_choice(parse, value, line, names, values, 4, &input->scroll_method,
                          "scroll_method is two_finger, edge, button or none, not '%s'"))
            input->scroll_method = old->scroll_method;
    } else if (strcmp(key, "click_method") == 0) {
        static const char *const names[] = {"button_areas", "clickfinger", "none"};
        static const int values[] = {LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS,
                                     LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER, LIBINPUT_CONFIG_CLICK_METHOD_NONE};
        if (!parse_choice(parse, value, line, names, values, 3, &input->click_method,
                          "click_method is button_areas, clickfinger or none, not '%s'"))
            input->click_method = old->click_method;
    } else if (strcmp(key, "layout") == 0 || strcmp(key, "variant") == 0 || strcmp(key, "options") == 0 ||
               strcmp(key, "model") == 0) {
        char **slot = key[0] == 'l' ? &input->layout : key[0] == 'v' ? &input->variant
                      : key[0] == 'o'                ? &input->options
                                                     : &input->model;
        free(*slot);
        *slot = dup_or_null(value);
    } else if (strcmp(key, "repeat_rate") == 0) {
        if (!parse_int(parse, value, line, 0, 1000, &input->repeat_rate, "a rate per second"))
            input->repeat_rate = old->repeat_rate;
    } else if (strcmp(key, "repeat_delay") == 0) {
        if (!parse_int(parse, value, line, 0, 10000, &input->repeat_delay, "a delay in ms"))
            input->repeat_delay = old->repeat_delay;
    } else {
        report(parse, line, "unknown input setting '%s'", key);
    }
}

/* [mode], [gaps] and [appearance]. A wrong value keeps the one there was. */
static void parse_setting(struct parse *parse, const char *section, const char *key, const char *value, int line)
{
    struct config *config = &parse->config;
    const struct config *old = parse->old;
    if (strcmp(section, "mode") == 0 && strcmp(key, "default") == 0) {
        if (strcmp(value, "tiling") == 0 || strcmp(value, "floating") == 0)
            config->tiling = strcmp(value, "tiling") == 0;
        else
            report(parse, line, "the mode is floating or tiling, not '%s'", value);
    } else if (strcmp(section, "gaps") == 0 && strcmp(key, "inner") == 0) {
        if (!parse_number(parse, value, line, 200, &config->gap_inner))
            config->gap_inner = old->gap_inner;
    } else if (strcmp(section, "gaps") == 0 && strcmp(key, "outer") == 0) {
        if (!parse_number(parse, value, line, 200, &config->gap_outer))
            config->gap_outer = old->gap_outer;
    } else if (strcmp(section, "appearance") == 0 && strcmp(key, "border_width") == 0) {
        if (!parse_number(parse, value, line, 20, &config->border_width))
            config->border_width = old->border_width;
    } else if (strcmp(section, "appearance") == 0 && strcmp(key, "cursor_theme") == 0) {
        /* A name, as in ~/.local/share/icons or /usr/share/icons; empty, the default. */
        free(config->cursor_theme);
        config->cursor_theme = *value && strcmp(value, "default") != 0 ? strdup(value) : NULL;
    } else if (strcmp(section, "appearance") == 0 && strcmp(key, "cursor_size") == 0) {
        if (!parse_int(parse, value, line, 8, 256, &config->cursor_size, "a size in pixels"))
            config->cursor_size = old->cursor_size;
    } else if (strcmp(section, "effects") == 0 && strcmp(key, "blur") == 0) {
        /* Namespace prefixes, separated by spaces; empty, false or none: no blur. */
        free(config->blur);
        config->blur = *value && strcmp(value, "false") != 0 && strcmp(value, "none") != 0 ? strdup(value) : NULL;
    } else if (strcmp(section, "idle") == 0 && strcmp(key, "lock_command") == 0) {
        free(config->lock_command);
        config->lock_command = *value ? strdup(value) : NULL;
    } else if (strcmp(section, "idle") == 0 &&
               (strcmp(key, "dim_after") == 0 || strcmp(key, "lock_after") == 0 ||
                strcmp(key, "screen_off_after") == 0 || strcmp(key, "suspend_after") == 0)) {
        /* Minutes; 0, never. */
        int *to = key[0] == 'd' ? &config->idle_dim : key[0] == 'l' ? &config->idle_lock
                : key[1] == 'c' ? &config->idle_off : &config->idle_suspend;
        const int *was = key[0] == 'd' ? &old->idle_dim : key[0] == 'l' ? &old->idle_lock
                       : key[1] == 'c' ? &old->idle_off : &old->idle_suspend;
        int minutes;
        if (parse_int(parse, value, line, 0, 24 * 60, &minutes, "minutes (0, never)"))
            *to = minutes * 60;
        else
            *to = *was;
    } else if (strcmp(section, "appearance") == 0 && strcmp(key, "title_bar_height") == 0) {
        if (!parse_int(parse, value, line, 16, 96, &config->title_height, "a height in pixels"))
            config->title_height = old->title_height;
    } else {
        report(parse, line, "unknown setting '%s'", key);
    }
}

static void config_free(struct config *config);

static bool binding_same_action(const struct binding *a, const struct binding *b)
{
    return a->action == b->action && a->argument == b->argument &&
           (a->command == b->command || (a->command && b->command && strcmp(a->command, b->command) == 0));
}

static void add_binding(struct parse *parse, struct binding binding)
{
    struct binding *grown = realloc(parse->config.bindings, (parse->config.count + 1) * sizeof *grown);
    if (!grown) {
        free(binding.command);
        return;
    }
    parse->config.bindings = grown;
    parse->config.bindings[parse->config.count++] = binding;
}

static bool parse_keys_quiet(struct parse *parse, const char *key, uint32_t *mods, xkb_keysym_t *sym)
{
    parse->quiet = true;
    bool ok = parse_keys(parse, key, 0, mods, sym);
    parse->quiet = false;
    if (ok && (*mods & MOD_PLACEHOLDER))
        *mods = (*mods & ~MOD_PLACEHOLDER) | parse->old->mod;
    return ok;
}

static bool parse_action_quiet(struct parse *parse, const char *value, struct binding *binding)
{
    parse->quiet = true;
    bool ok = parse_action(parse, value, 0, binding);
    parse->quiet = false;
    return ok;
}

/* A [keys] line with a mistake keeps the binding it was: the one for the
   same keys when only the action is wrong, else the one for the same
   action when the keys are. Kept once the whole file is read, if nothing
   else took those keys. */
static void keep_old_binding(struct parse *parse, const char *key, const char *value, int line)
{
    struct binding wanted = {0};
    bool keys = parse_keys_quiet(parse, key, &wanted.mods, &wanted.sym);
    bool action = !keys && parse_action_quiet(parse, value, &wanted);
    for (size_t i = 0; (keys || action) && i < parse->old->count; ++i) {
        const struct binding *old = &parse->old->bindings[i];
        if (keys ? old->mods == wanted.mods && old->sym == wanted.sym : binding_same_action(old, &wanted)) {
            struct kept *grown = realloc(parse->kept, (parse->kept_count + 1) * sizeof *grown);
            if (grown) {
                parse->kept = grown;
                parse->kept[parse->kept_count++] = (struct kept){.index = i, .line = line, .by_action = !keys};
            }
        }
    }
    free(wanted.command);
}

static void parse_line(void *data, const char *section, const char *key, const char *value, int line)
{
    struct parse *parse = data;
    while (parse->header < parse->header_count && parse->headers[parse->header] < line)
        parse->section_line = parse->headers[parse->header++];
    if (!key) {
        report(parse, line, "%s", "not a key = value line");
        return;
    }
    if (strcmp(section, "rule") == 0) {
        parse_rule(parse, key, value, line);
        return;
    }
    if (strcmp(section, "monitor") == 0) {
        parse_monitor(parse, key, value, line);
        return;
    }
    if (strcmp(section, "input") == 0) {
        parse_input(parse, key, value, line);
        return;
    }
    static const char *const sections[] = {"mode", "gaps", "appearance", "effects", "idle"};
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
        !parse_action(parse, value, line, &binding)) {
        free(binding.command);
        keep_old_binding(parse, key, value, line);
        return;
    }
    add_binding(parse, binding);
}

static void free_rule(struct rule *rule)
{
    free(rule->app_id);
    free(rule->title);
    free(rule->monitor);
}

static void config_free(struct config *config)
{
    for (size_t i = 0; i < config->count; ++i)
        free(config->bindings[i].command);
    free(config->bindings);
    for (size_t i = 0; i < config->rule_count; ++i)
        free_rule(&config->rules[i]);
    free(config->rules);
    for (size_t i = 0; i < config->monitor_count; ++i)
        free(config->monitors[i].name);
    free(config->monitors);
    free(config->cursor_theme);
    free(config->blur);
    free(config->lock_command);
    free(config->input.layout);
    free(config->input.variant);
    free(config->input.options);
    free(config->input.model);
    *config = (struct config){0};
}

/* What livia has before any file: dwl's config.h settings. */
static struct config config_defaults(void)
{
    return (struct config){
        .gap_inner = 8, .gap_outer = 8, .border_width = 2, .title_height = 32, .cursor_size = 24,
        .input = {.tap_to_click = true, .tap_and_drag = true, .drag_lock = true, .disable_while_typing = true,
                  .accel = LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE, .scroll_method = LIBINPUT_CONFIG_SCROLL_2FG,
                  .click_method = LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS, .repeat_rate = 25,
                  .repeat_delay = 600},
    };
}

/* The file's [rule] and [monitor] lines, which desk's reader doesn't pass:
   a section's settings are told from the next one's by them. */
static int *section_lines(const char *text, size_t length, size_t *count)
{
    int *lines = NULL;
    size_t used = 0, capacity = 0;
    int number = 0;
    for (size_t start = 0; start < length;) {
        const char *end = memchr(text + start, '\n', length - start);
        size_t size = end ? (size_t)(end - (text + start)) : length - start;
        ++number;
        const char *p = text + start;
        while (size && (*p == ' ' || *p == '\t'))
            ++p, --size;
        if (size && *p == '[') {
            if (used == capacity) {
                capacity = capacity ? capacity * 2 : 16;
                int *grown = realloc(lines, capacity * sizeof *grown);
                if (!grown)
                    break;
                lines = grown;
            }
            lines[used++] = number;
        }
        start = (size_t)(p - text) + size + 1;
    }
    *count = used;
    return lines;
}

static char *read_file(const char *path, size_t *length, int *error)
{
    FILE *file = fopen(path, "re");
    if (!file) {
        *error = errno;
        return NULL;
    }
    char *text = malloc(1 << 20);
    size_t got = text ? fread(text, 1, 1 << 20, file) : 0;
    *error = !text ? ENOMEM : ferror(file) ? EIO : 0;
    fclose(file);
    if (*error) {
        free(text);
        return NULL;
    }
    *length = got;
    return text;
}

/* Saved: what changed applied to the windows, the input devices and the
   outputs. Not at the first load, before any of them exists. */
static void config_applied(const struct config *old)
{
    if (old->title_height != livia.config.title_height)
        window_title_height_changed(old->title_height);
    input_configure(old);
    if (old->cursor_size != livia.config.cursor_size ||
        (old->cursor_theme == NULL) != (livia.config.cursor_theme == NULL) ||
        (old->cursor_theme && strcmp(old->cursor_theme, livia.config.cursor_theme) != 0))
        input_cursor_theme();
    outputs_configure();
    window_layout(); /* Gaps and borders apply at once. */
    protocols_idle_configure();
}

/* Read the file into livia.config. A file that can't be read keeps the
   settings there were; one with mistakes keeps every line that's right,
   and for a wrong one the value it had. */
static void config_load(void)
{
    static bool loaded;
    struct config defaults = config_defaults();
    const char *slash = strrchr(livia.config_path, '/');
    struct parse parse = {.name = slash ? slash + 1 : livia.config_path, .config = defaults,
                          .old = loaded ? &livia.config : &defaults, .rule_line = -1, .monitor_line = -1};
    int error;
    size_t length = 0;
    char *text = read_file(livia.config_path, &length, &error);
    if (!text) {
        fprintf(stderr, "livia: can't read %s: %s; the settings stay as they were\n", livia.config_path,
                strerror(error));
        return;
    }
    parse.headers = section_lines(text, length, &parse.header_count);
    desk_ini_parse(text, length, parse_line, &parse);
    free(text);
    free(parse.headers);

    /* The bindings kept for lines with mistakes, unless their keys were taken. */
    for (size_t i = 0; i < parse.kept_count; ++i) {
        const struct binding *old = &parse.old->bindings[parse.kept[i].index];
        /* Not if its keys are bound now, nor, found by its action, if that
           action is bound to other keys now (moved, not misspelt). */
        bool taken = false;
        for (size_t j = 0; j < parse.config.count && !taken; ++j)
            taken = (parse.config.bindings[j].mods == old->mods && parse.config.bindings[j].sym == old->sym) ||
                    (parse.kept[i].by_action && binding_same_action(&parse.config.bindings[j], old));
        if (taken)
            continue;
        struct binding copy = *old;
        if (old->command && !(copy.command = strdup(old->command)))
            continue;
        fprintf(stderr, "livia: %s:%d: kept what it was before\n", parse.name, parse.kept[i].line);
        add_binding(&parse, copy);
    }
    free(parse.kept);

    uint32_t mod = parse.mod ? parse.mod : livia.nested ? WLR_MODIFIER_ALT : WLR_MODIFIER_LOGO;
    for (size_t i = 0; i < parse.config.count; ++i) {
        struct binding *binding = &parse.config.bindings[i];
        if (binding->mods & MOD_PLACEHOLDER)
            binding->mods = (binding->mods & ~MOD_PLACEHOLDER) | mod;
    }
    parse.config.mod = mod;
    struct config old = livia.config;
    livia.config = parse.config;
    if (loaded)
        config_applied(&old);
    loaded = true;
    config_free(&old);
}

/* What every rule for this window says, later rules over earlier ones. */
void config_rules(const char *app_id, const char *title, struct rule_result *result)
{
    *result = (struct rule_result){.floating = UNSET, .on_top = UNSET, .sticky = UNSET, .title_bar = UNSET,
                                   .tag = UNSET, .x = UNSET, .y = UNSET};
    for (size_t i = 0; i < livia.config.rule_count; ++i) {
        const struct rule *rule = &livia.config.rules[i];
        if (!rule->app_id && !rule->title)
            continue;
        if (rule->app_id && fnmatch(rule->app_id, app_id ? app_id : "", 0) != 0)
            continue;
        if (rule->title && fnmatch(rule->title, title ? title : "", 0) != 0)
            continue;
        if (rule->floating != UNSET)
            result->floating = rule->floating;
        if (rule->on_top != UNSET)
            result->on_top = rule->on_top;
        if (rule->sticky != UNSET)
            result->sticky = rule->sticky;
        if (rule->title_bar != UNSET)
            result->title_bar = rule->title_bar;
        if (rule->tag != UNSET)
            result->tag = rule->tag;
        if (rule->width)
            result->width = rule->width, result->height = rule->height;
        if (rule->centred)
            result->centred = true, result->x = result->y = UNSET;
        else if (rule->x != UNSET)
            result->centred = false, result->x = rule->x, result->y = rule->y;
        if (rule->monitor)
            result->monitor = rule->monitor;
    }
}

/* The [monitor] for an output: the one with its name, else one for "*". */
const struct monitor_rule *config_monitor(const char *name)
{
    const struct monitor_rule *any = NULL;
    for (size_t i = 0; i < livia.config.monitor_count; ++i) {
        const struct monitor_rule *monitor = &livia.config.monitors[i];
        if (monitor->name && name && strcmp(monitor->name, name) == 0)
            return monitor;
        if (monitor->name && strcmp(monitor->name, "*") == 0 && !any)
            any = monitor;
    }
    return any;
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

/* The greeter: no file, so no bindings past VT switching, and the
   defaults for the rest. Nothing is written into the greeter user's home. */
void config_setup_greeter(void)
{
    livia.config = config_defaults();
    livia.config.mod = WLR_MODIFIER_LOGO;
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
