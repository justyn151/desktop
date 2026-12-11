#define _GNU_SOURCE
#include "callia.h"

#include <ctype.h>
#include <errno.h>
#include <fontconfig/fontconfig.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include "desk.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

/* Limits for one component: what a runaway script can cost. */
#define RUN_MILLISECONDS 50 /* For loading, each build and each callback. */
#define LUA_MEMORY (64u << 20)
#define MAX_DEPTH 64
#define MAX_NODES 20000
#define SOURCE_BYTES (4 << 20)
#define OUTPUT_BYTES (64 << 10) /* What a command's output may be. */
#define FILE_BYTES (1 << 20)    /* What files.read reads. */
#define MAX_COMMANDS 64
#define MAX_FILES 64

double now_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + now.tv_nsec / 1e9;
}

const char *const prop_names[PROP_COUNT] = {
    "width", "height", "opacity", "translate_x", "translate_y", "scale",
    "rotation", "radius", "border", "background", "color", "border_color",
    "skew_x", "skew_y", "tilt", "reveal", "from", "to", "progress",
    "weight", "stretch", "round", "fill", "shape", "amplitude", "ring", "ring_color",
};

/* callia.keep */

struct kept {
    char *name;
    int type; /* LUA_TNIL, LUA_TBOOLEAN, LUA_TNUMBER or LUA_TSTRING. */
    double number;
    lua_Integer integer;
    bool is_integer;
    bool boolean;
    char *string;
};

struct KeepStore {
    struct kept *items;
    size_t count;
};

KeepStore *keep_new(void)
{
    return calloc(1, sizeof(KeepStore));
}

void keep_free(KeepStore *keep)
{
    if (!keep)
        return;
    for (size_t i = 0; i < keep->count; ++i) {
        free(keep->items[i].name);
        free(keep->items[i].string);
    }
    free(keep->items);
    free(keep);
}

static struct kept *keep_find(KeepStore *keep, const char *name)
{
    for (size_t i = 0; i < keep->count; ++i) {
        if (strcmp(keep->items[i].name, name) == 0)
            return &keep->items[i];
    }
    return NULL;
}

/* Scripts */

struct cell {
    Script *script;
    uint32_t id;       /* Its place in by_id, which scopes remember it by. */
    uint64_t changed;  /* The serial of its latest change. */
    bool read;    /* A binding read it in the latest build. */
    bool watched; /* An on_change source read it: setting it runs those again. */
    char *keep;   /* Its callia.keep name, or NULL. */
};

struct timer {
    double next, interval; /* interval 0: once. */
    int function;          /* Registry reference; LUA_NOREF when stopped, and the slot free. */
    unsigned generation;   /* Which handle owns the slot. */
};

struct timer_handle {
    size_t index;
    unsigned generation;
};

enum command_kind { COMMAND_POLL, COMMAND_WATCH, COMMAND_ONCE };

struct command {
    enum command_kind kind;
    char *line;
    int cell;       /* Registry reference to the cell it fills. */
    double every;   /* Poll: seconds between runs. */
    pid_t pid;      /* 0 when not running. */
    int fd;         /* Its standard output; -1 when not running. */
    char *output;
    size_t length;
    double next;    /* When to start it again. */
    double started;
    double backoff; /* Watch: seconds before restarting one that quit. */
    int callback;   /* Once: the function its output goes to. */
    bool done;      /* Once: finished, to be taken out before the next poll. */
};

struct watched_file {
    char *path;
    DeskWatch watch;
    int cell;
};

/* callia.on_change(source, callback). */
struct effect {
    int source, callback, previous; /* Registry references. */
    unsigned watches;               /* What source read last time. */
    bool states;                    /* It read a state last time. */
    bool pending;
};

/* What some code read: WATCH_* bits, and states by id. */
struct reads {
    unsigned watches;
    uint32_t *cells;
    int count, capacity;
};

/* A function child, as a scope. A build copies what it made when nothing
   it or the scopes inside it read has changed; reads again what it
   returned, without calling it, when only something a scope inside read
   has; and calls it when something it read itself has. */
struct scope {
    uint64_t key;        /* Its parent's key and its place among the parent's children. */
    uint64_t parent_key;
    int index;           /* How many children the parent had before it: its widgets' keys follow. */
    uint64_t serial;     /* When it was last known clean: changes after it count. */
    struct reads own;    /* Its function's reads, and its widgets' bindings' outside the scopes inside. */
    struct reads deep;   /* ... and the scopes' inside it. */
    bool styled;         /* It made a hovered or pressed with a binding... */
    uint64_t hover;      /* ... so the pointer it was built for counts too. */
    Node **nodes;        /* What it made, as built, in the table's arena. */
    int node_count;
    int result;          /* Registry reference to what its function returned. */
    int nested;          /* How many scopes inside it follow it in the table. */
    int function, item;  /* A row's: its row function and item, as registry references; equal ones are needed. */
};

/* The scopes of one slot's builds (a surface; NULL for the build without
   one): the last good build's, and the one being made. */
struct scope_table {
    const void *slot;
    Tree arena;
    struct scope *items;
    size_t count, capacity;
};

struct Script {
    lua_State *L;
    char *name;
    const Theme *theme;
    KeepStore *keep;
    size_t memory;
    struct timespec deadline;

    int root; /* Registry reference to the Layer table. */
    int on_message; /* Registry reference to callia.on_message's function, or LUA_NOREF. */
    bool building, dirty;
    char *focus_request; /* callia.focus(id): the widget to focus after the next build. */
    char *show_request;  /* callia.show(id): the widget to scroll into view after it. */
    unsigned watches;

    struct cell **cells;
    size_t cell_count, cell_capacity;
    struct timer *timers;
    size_t timer_count;
    struct command *commands;
    size_t command_count;
    struct watched_file *files;
    size_t file_count;
    struct effect *effects;
    size_t effect_count;
    bool effects_pending;
    bool tracking;     /* An on_change source is running: reads go to tracked. */
    unsigned tracked;
    bool tracked_state; /* ... and it read a state. */

    char *error; /* From a callback, not yet taken. */
    char *taken;

    /* The build in progress. */
    Tree *tree;
    const BuildContext *context;
    int handlers; /* Stack index of the table of widgets with handlers, by key; 0 for none. */
    int old_handlers; /* Stack index of the slot's last handler table; 0 for none. */

    /* Scopes. Every change to a state or a service gets the next serial. */
    uint64_t serial;
    uint64_t watch_serial[32]; /* By WATCH_* bit: its latest touch. */
    struct cell **by_id;       /* Every state by id; NULL once collected. */
    size_t id_count, id_capacity;
    struct scope_table *tables;
    size_t table_count;
    bool scoping;              /* Off for CALLIA_CHECK's full build. */
    struct scope_table next;   /* The scopes of the build in progress. */
    const struct scope_table *last;
    int open[32];              /* The scopes running, outermost first, as indexes into next. */
    int open_count;
    int fresh;                 /* Inside a scope whose function ran: what it made is new. */
    uint64_t checked[64];      /* Widgets CALLIA_CHECK has spoken of, each once. */
    size_t checked_count;
    int nodes;
    const char *path[MAX_DEPTH + 1];
    int depth;
};

/* The registry's table of handler tables, by slot. */
static const char handlers_key = 0;

static Script *script_of(lua_State *L)
{
    return *(Script **)lua_getextraspace(L);
}

static void reads_cell(Script *script, struct reads *reads, uint32_t id)
{
    for (int i = 0; i < reads->count; ++i) {
        if (reads->cells[i] == id)
            return;
    }
    if (reads->count == reads->capacity) {
        int capacity = reads->capacity ? reads->capacity * 2 : 4;
        uint32_t *grown = realloc(reads->cells, sizeof *grown * (size_t)capacity);
        if (!grown)
            luaL_error(script->L, "out of memory");
        reads->cells = grown;
        reads->capacity = capacity;
    }
    reads->cells[reads->count++] = id;
}

/* A state (by id) or services (what, WATCH_* bits) read: the innermost
   running scope's own, and every running scope's deep. */
static void scope_cell(Script *script, uint32_t id)
{
    for (int i = 0; i < script->open_count; ++i) {
        struct scope *scope = &script->next.items[script->open[i]];
        reads_cell(script, &scope->deep, id);
        if (i == script->open_count - 1)
            reads_cell(script, &scope->own, id);
    }
}

static void scope_watch(Script *script, unsigned what)
{
    for (int i = 0; i < script->open_count; ++i) {
        struct scope *scope = &script->next.items[script->open[i]];
        scope->deep.watches |= what;
        if (i == script->open_count - 1)
            scope->own.watches |= what;
    }
}

static void *lua_allocate(void *data, void *pointer, size_t old_size, size_t new_size)
{
    Script *script = data;
    if (!pointer)
        old_size = 0;
    if (new_size == 0) {
        free(pointer);
        script->memory -= old_size;
        return NULL;
    }
    if (new_size > old_size && script->memory + (new_size - old_size) > LUA_MEMORY)
        return NULL;
    void *grown = realloc(pointer, new_size);
    if (grown)
        script->memory = script->memory - old_size + new_size;
    return grown;
}

static void start_clock(Script *script)
{
    clock_gettime(CLOCK_MONOTONIC, &script->deadline);
    script->deadline.tv_nsec += RUN_MILLISECONDS * 1000000L;
    if (script->deadline.tv_nsec >= 1000000000L) {
        script->deadline.tv_sec++;
        script->deadline.tv_nsec -= 1000000000L;
    }
}

static void time_hook(lua_State *L, lua_Debug *debug)
{
    (void)debug;
    Script *script = script_of(L);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (now.tv_sec > script->deadline.tv_sec ||
        (now.tv_sec == script->deadline.tv_sec && now.tv_nsec > script->deadline.tv_nsec))
        luaL_error(L, "took longer than %d ms, stopped", RUN_MILLISECONDS);
}

/* Things that last (timers, commands, cells) are made when the file runs or
   in callbacks, not in bindings, which run again on every change. */
static void not_in_binding(lua_State *L, const char *what)
{
    if (script_of(L)->building)
        luaL_error(L, "%s inside a binding would make a new one on every change: make it at the top of the "
                      "file",
                   what);
}

static void runtime_error(Script *script, const char *message)
{
    fprintf(stderr, "callia: %s\n", message);
    free(script->error);
    script->error = strdup(message);
}

static void name_message(const Script *script, const char *message, int status, char *error, size_t error_size);

/* Call the function below its nargs arguments, time-limited; an error goes
   to runtime_error, naming the file. */
static void call_callback(Script *script, int nargs)
{
    lua_State *L = script->L;
    start_clock(script);
    int status = lua_pcall(L, nargs, 0, 0);
    if (status != LUA_OK) {
        char text[1024];
        name_message(script, lua_tostring(L, -1), status, text, sizeof text);
        runtime_error(script, text);
        lua_pop(L, 1);
    }
}

/* The same, and whether the function returned something true. */
static bool call_callback_result(Script *script, int nargs)
{
    lua_State *L = script->L;
    start_clock(script);
    int status = lua_pcall(L, nargs, 1, 0);
    if (status != LUA_OK) {
        char text[1024];
        name_message(script, lua_tostring(L, -1), status, text, sizeof text);
        runtime_error(script, text);
        lua_pop(L, 1);
        return false;
    }
    bool result = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return result;
}

/* Widgets */

static const char *const widget_names[] = {"Layer", "Window", "Box",  "Stack",  "Row",   "Column", "Spacer",
                                           "Text",  "Icon", "Image", "Input", "Scroll", "List", "Arc",
                                           "Wave",  "Popup"};

/* Row { ... }: mark the table with its widget name. Text "hi" and Icon "x"
   take a bare string. */
static int widget_new(lua_State *L)
{
    const char *name = lua_tostring(L, lua_upvalueindex(1));
    if (lua_type(L, 1) == LUA_TSTRING) {
        lua_createtable(L, 1, 1);
        lua_pushvalue(L, 1);
        lua_rawseti(L, -2, 1);
    } else if (lua_type(L, 1) == LUA_TTABLE) {
        lua_settop(L, 1);
    } else if (lua_isnoneornil(L, 1)) {
        lua_newtable(L);
    } else {
        return luaL_error(L, "%s takes a table, got %s", name, luaL_typename(L, 1));
    }
    lua_pushstring(L, name);
    lua_setfield(L, -2, "__widget");
    return 1;
}

/* Colors */

static void push_color(lua_State *L, Color c)
{
    char text[16];
    int r = (int)lroundf(c.r * 255), g = (int)lroundf(c.g * 255), b = (int)lroundf(c.b * 255);
    int a = (int)lroundf(c.a * 255);
    if (a == 255)
        snprintf(text, sizeof text, "#%02x%02x%02x", r, g, b);
    else
        snprintf(text, sizeof text, "#%02x%02x%02x%02x", r, g, b, a);
    lua_pushstring(L, text);
}

static bool check_color(lua_State *L, int index, Color *color)
{
    return lua_type(L, index) == LUA_TSTRING && color_parse(lua_tostring(L, index), color);
}

/* callia.alpha("#rrggbb", 0.5) -> "#rrggbb80" */
static int callia_alpha(lua_State *L)
{
    Color color;
    if (!check_color(L, 1, &color))
        return luaL_argerror(L, 1, "expected a color such as \"#1e1e2e\"");
    double alpha = luaL_checknumber(L, 2);
    alpha = alpha < 0 ? 0 : alpha > 1 ? 1 : alpha;
    color.a = (float)(color.a * alpha);
    push_color(L, color);
    return 1;
}

/* callia.scheme(seed, dark, variant): every Material role of the scheme
   for seed ("#rrggbb", as media.seed), light or dark (the theme's mode by
   default), tonal_spot by default: { primary = "#...", on_primary = ...,
   surface_container = ..., ... }, by the names theme uses. */
static int callia_scheme(lua_State *L)
{
    Color seed;
    if (!check_color(L, 1, &seed))
        return luaL_argerror(L, 1, "expected a seed colour such as \"#4285f4\"");
    bool dark = lua_isnoneornil(L, 2) ? script_of(L)->theme->dark : lua_toboolean(L, 2);
    int variant = DESK_SCHEME_TONAL_SPOT;
    if (!lua_isnoneornil(L, 3)) {
        variant = desk_scheme_variant_from_name(luaL_checkstring(L, 3));
        if (variant < 0)
            return luaL_argerror(L, 3, "a variant: tonal_spot, neutral, vibrant, expressive or monochrome");
    }
    uint32_t rgb = (uint32_t)lroundf(seed.r * 255) << 16 | (uint32_t)lroundf(seed.g * 255) << 8 |
                   (uint32_t)lroundf(seed.b * 255);
    uint32_t roles[DESK_M3_ROLE_COUNT];
    desk_scheme(rgb, (enum desk_scheme_variant)variant, dark, roles);
    lua_createtable(L, 0, DESK_M3_ROLE_COUNT);
    for (int i = 0; i < DESK_M3_ROLE_COUNT; ++i) {
        uint32_t c = roles[i];
        push_color(L, (Color){(c >> 16 & 0xff) / 255.0f, (c >> 8 & 0xff) / 255.0f, (c & 0xff) / 255.0f, 1});
        lua_setfield(L, -2, desk_scheme_role_name((enum desk_scheme_role)i));
    }
    return 1;
}

/* callia.mix(a, b, t): t = 0 is a, 1 is b. */
static int callia_mix(lua_State *L)
{
    Color a, b;
    if (!check_color(L, 1, &a))
        return luaL_argerror(L, 1, "expected a color");
    if (!check_color(L, 2, &b))
        return luaL_argerror(L, 2, "expected a color");
    float t = (float)luaL_checknumber(L, 3);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    push_color(L, (Color){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t});
    return 1;
}

static int callia_log(lua_State *L)
{
    int count = lua_gettop(L);
    luaL_Buffer buffer;
    luaL_buffinit(L, &buffer);
    for (int i = 1; i <= count; ++i) {
        if (i > 1)
            luaL_addchar(&buffer, ' ');
        luaL_tolstring(L, i, NULL);
        luaL_addvalue(&buffer);
    }
    luaL_pushresult(&buffer);
    lua_Debug where;
    if (lua_getstack(L, 1, &where) && lua_getinfo(L, "Sl", &where) && where.currentline > 0)
        fprintf(stderr, "callia: %s:%d: %s\n", where.short_src, where.currentline, lua_tostring(L, -1));
    else
        fprintf(stderr, "callia: %s: %s\n", script_of(L)->name, lua_tostring(L, -1));
    return 0;
}

/* Cells: state(), callia.keep(), and what commands and files fill. A binding
   that reads .value makes the component build again when it changes. */

#define CELL "callia.cell"

static void cell_forget(Script *script, struct cell *cell)
{
    for (size_t i = 0; i < script->cell_count; ++i) {
        if (script->cells[i] == cell) {
            script->cells[i] = script->cells[--script->cell_count];
            return;
        }
    }
}

static int cell_gc(lua_State *L)
{
    struct cell *cell = luaL_checkudata(L, 1, CELL);
    if (cell->script) {
        if (cell->id < cell->script->id_count)
            cell->script->by_id[cell->id] = NULL;
        cell_forget(cell->script, cell);
    }
    free(cell->keep);
    cell->keep = NULL;
    return 0;
}

static int cell_index(lua_State *L)
{
    struct cell *cell = luaL_checkudata(L, 1, CELL);
    const char *key = lua_tostring(L, 2);
    if (!key || strcmp(key, "value") != 0)
        return luaL_error(L, "a state has only .value, not .%s", key ? key : luaL_typename(L, 2));
    if (cell->script->building) {
        cell->read = true;
        scope_cell(cell->script, cell->id);
    }
    if (cell->script->tracking) {
        cell->watched = true;
        cell->script->tracked_state = true;
    }
    lua_getiuservalue(L, 1, 1);
    return 1;
}

/* A state an on_change source read was set: run again every source that
   reads states. Its callback still only runs when its value is different. */
static void cell_changed(struct cell *cell)
{
    Script *script = cell->script;
    cell->changed = ++script->serial;
    if (cell->read)
        script->dirty = true;
    if (!cell->watched)
        return;
    for (size_t i = 0; i < script->effect_count; ++i) {
        if (script->effects[i].states) {
            script->effects[i].pending = true;
            script->effects_pending = true;
        }
    }
}

static void cell_store(lua_State *L, struct cell *cell, int value)
{
    if (cell->keep) {
        int type = lua_type(L, value);
        if (type != LUA_TNIL && type != LUA_TBOOLEAN && type != LUA_TNUMBER && type != LUA_TSTRING)
            luaL_error(L, "callia.keep holds nil, true or false, numbers and strings, not a %s", lua_typename(L, type));
        struct kept *kept = keep_find(cell->script->keep, cell->keep);
        if (kept) {
            free(kept->string);
            kept->string = NULL;
            kept->type = type;
            if (type == LUA_TNUMBER) {
                kept->is_integer = lua_isinteger(L, value);
                kept->integer = lua_tointeger(L, value);
                kept->number = lua_tonumber(L, value);
            }
            else if (type == LUA_TBOOLEAN)
                kept->boolean = lua_toboolean(L, value);
            else if (type == LUA_TSTRING)
                kept->string = strdup(lua_tostring(L, value));
        }
    }
    lua_pushvalue(L, value);
    lua_setiuservalue(L, 1, 1);
    cell_changed(cell);
}

static int cell_newindex(lua_State *L)
{
    struct cell *cell = luaL_checkudata(L, 1, CELL);
    const char *key = lua_tostring(L, 2);
    if (!key || strcmp(key, "value") != 0)
        return luaL_error(L, "a state has only .value");
    if (cell->script->building)
        return luaL_error(L, "a binding changed a state: bindings only read, callbacks and timers change");
    cell_store(L, cell, 3);
    return 0;
}

static int cell_tostring(lua_State *L)
{
    luaL_checkudata(L, 1, CELL);
    lua_getiuservalue(L, 1, 1);
    lua_pushfstring(L, "state(%s)", luaL_tolstring(L, -1, NULL));
    return 1;
}

/* Push a new cell holding the value at index value. */
static struct cell *cell_new(lua_State *L, int value)
{
    Script *script = script_of(L);
    value = lua_absindex(L, value);
    if (script->cell_count == script->cell_capacity) {
        size_t capacity = script->cell_capacity ? script->cell_capacity * 2 : 16;
        struct cell **grown = realloc(script->cells, capacity * sizeof *grown);
        if (!grown)
            luaL_error(L, "out of memory");
        script->cells = grown;
        script->cell_capacity = capacity;
    }
    if (script->id_count == script->id_capacity) {
        size_t capacity = script->id_capacity ? script->id_capacity * 2 : 64;
        struct cell **grown = realloc(script->by_id, capacity * sizeof *grown);
        if (!grown)
            luaL_error(L, "out of memory");
        script->by_id = grown;
        script->id_capacity = capacity;
    }
    struct cell *cell = lua_newuserdatauv(L, sizeof *cell, 1);
    *cell = (struct cell){.script = script, .id = (uint32_t)script->id_count};
    script->by_id[script->id_count++] = cell;
    luaL_setmetatable(L, CELL);
    lua_pushvalue(L, value);
    lua_setiuservalue(L, -2, 1);
    script->cells[script->cell_count++] = cell;
    return cell;
}

static int state_new(lua_State *L)
{
    not_in_binding(L, "state()");
    lua_settop(L, 1);
    cell_new(L, 1);
    return 1;
}

/* callia.keep("name", initial): a state that survives the file being saved. */
static int callia_keep(lua_State *L)
{
    not_in_binding(L, "callia.keep()");
    Script *script = script_of(L);
    const char *name = luaL_checkstring(L, 1);
    lua_settop(L, 2);
    struct kept *kept = keep_find(script->keep, name);
    if (kept) {
        if (kept->type == LUA_TNUMBER && kept->is_integer)
            lua_pushinteger(L, kept->integer);
        else if (kept->type == LUA_TNUMBER)
            lua_pushnumber(L, kept->number);
        else if (kept->type == LUA_TBOOLEAN)
            lua_pushboolean(L, kept->boolean);
        else if (kept->type == LUA_TSTRING)
            lua_pushstring(L, kept->string);
        else
            lua_pushnil(L);
    } else {
        int type = lua_type(L, 2);
        if (type != LUA_TNIL && type != LUA_TBOOLEAN && type != LUA_TNUMBER && type != LUA_TSTRING)
            return luaL_error(L, "callia.keep holds nil, true or false, numbers and strings, not a %s",
                              lua_typename(L, type));
        struct kept *grown = realloc(script->keep->items, (script->keep->count + 1) * sizeof *grown);
        if (!grown)
            return luaL_error(L, "out of memory");
        script->keep->items = grown;
        kept = &grown[script->keep->count++];
        *kept = (struct kept){.name = strdup(name), .type = type};
        if (type == LUA_TNUMBER) {
            kept->is_integer = lua_isinteger(L, 2);
            kept->integer = lua_tointeger(L, 2);
            kept->number = lua_tonumber(L, 2);
        }
        else if (type == LUA_TBOOLEAN)
            kept->boolean = lua_toboolean(L, 2);
        else if (type == LUA_TSTRING)
            kept->string = strdup(lua_tostring(L, 2));
        lua_pushvalue(L, 2);
    }
    struct cell *cell = cell_new(L, -1);
    cell->keep = strdup(name);
    return 1;
}

/* Set the cell behind a registry reference to the value on top (popped). */
static void cell_set(Script *script, int reference)
{
    lua_State *L = script->L;
    lua_rawgeti(L, LUA_REGISTRYINDEX, reference);
    struct cell *cell = lua_touserdata(L, -1);
    lua_insert(L, -2);
    lua_setiuservalue(L, -2, 1);
    lua_pop(L, 1);
    if (cell)
        cell_changed(cell);
}

/* Timers: callia.every(seconds, f) and callia.after(seconds, f). */

#define TIMER "callia.timer"

static int timer_add(lua_State *L, bool repeat)
{
    not_in_binding(L, repeat ? "callia.every()" : "callia.after()");
    Script *script = script_of(L);
    double seconds = luaL_checknumber(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!(seconds >= 0.01 && seconds <= 1e7))
        return luaL_argerror(L, 1, "expected seconds from 0.01");
    /* A stopped timer's slot is used again; the generation keeps its old
       handle from stopping the new one. */
    size_t index = 0;
    while (index < script->timer_count && script->timers[index].function != LUA_NOREF)
        ++index;
    if (index == script->timer_count) {
        if (script->timer_count >= 4096)
            return luaL_error(L, "more than 4096 timers");
        struct timer *grown = realloc(script->timers, (script->timer_count + 1) * sizeof *grown);
        if (!grown)
            return luaL_error(L, "out of memory");
        script->timers = grown;
        grown[script->timer_count++] = (struct timer){.function = LUA_NOREF};
    }
    struct timer_handle *handle = lua_newuserdatauv(L, sizeof *handle, 0);
    luaL_setmetatable(L, TIMER);
    lua_pushvalue(L, 2);
    struct timer *timer = &script->timers[index];
    timer->function = luaL_ref(L, LUA_REGISTRYINDEX);
    timer->next = now_seconds() + seconds;
    timer->interval = repeat ? seconds : 0;
    timer->generation++;
    *handle = (struct timer_handle){index, timer->generation};
    return 1;
}

/* callia.on_change(source, callback): source() runs again whenever a
   service or state it read changes, and callback(now, before) runs when its value
   is different, for side effects such as showing the OSD. Not at the
   start: the first value is only remembered. */
static int run_source(lua_State *L)
{
    Script *script = script_of(L);
    script->tracking = true;
    script->tracked = 0;
    script->tracked_state = false;
    lua_call(L, 0, 1);
    script->tracking = false;
    return 1;
}

static int callia_on_change(lua_State *L)
{
    not_in_binding(L, "callia.on_change()");
    Script *script = script_of(L);
    luaL_checktype(L, 1, LUA_TFUNCTION);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (script->effect_count >= 256)
        return luaL_error(L, "more than 256 callia.on_change");
    struct effect *grown = realloc(script->effects, (script->effect_count + 1) * sizeof *grown);
    if (!grown)
        return luaL_error(L, "out of memory");
    script->effects = grown;
    lua_pushcfunction(L, run_source);
    lua_pushvalue(L, 1);
    int status = lua_pcall(L, 1, 1, 0);
    script->tracking = false;
    if (status != LUA_OK)
        return lua_error(L);
    struct effect *effect = &script->effects[script->effect_count++];
    effect->watches = script->tracked;
    effect->states = script->tracked_state;
    effect->pending = false;
    /* The value in a table of its own: luaL_ref gives every nil the one
       LUA_REFNIL, and a nil stored in the registry leaves a hole that the
       next ref fills. */
    lua_createtable(L, 1, 0);
    lua_insert(L, -2);
    lua_rawseti(L, -2, 1);
    effect->previous = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushvalue(L, 2);
    effect->callback = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushvalue(L, 1);
    effect->source = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

/* callia.on_message(function(...) end): what `callia msg NAME ...` sends
   this component, its words as arguments. */
/* callia.send(name, word, ...): hand words to another component's
   callia.on_message, as `callia msg` does, on the loop's next turn. */
static int callia_send(lua_State *L)
{
    int count = lua_gettop(L);
    if (count < 1 || count > 64)
        return luaL_error(L, "callia.send(component, word, ...): from 1 to 64 arguments");
    char *words[64];
    for (int i = 0; i < count; ++i)
        words[i] = (char *)luaL_checkstring(L, i + 1);
    if (!components_post(count, words))
        return luaL_error(L, "out of memory");
    return 0;
}

/* callia.bounds(id): where the widget with this id is on its output,
   { x, y, width, height, output_width, output_height, area = { x, y,
   width, height } }, area what the bars leave of the output, or nil. For a panel to grow out of the button
   that opened it: send these with the message. */
static int callia_bounds(lua_State *L)
{
    const char *id = luaL_checkstring(L, 1);
    float r[11];
    if (!component_bounds(script_of(L), id, r)) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 6);
    static const char *const keys[] = {"x", "y", "width", "height", "output_width", "output_height"};
    for (int i = 0; i < 6; ++i) {
        lua_pushnumber(L, r[i]);
        lua_setfield(L, -2, keys[i]);
    }
    /* What the bars leave: where a surface that keeps clear of them is. */
    lua_createtable(L, 0, 4);
    for (int i = 0; i < 4; ++i) {
        lua_pushnumber(L, r[6 + i]);
        lua_setfield(L, -2, keys[i]);
    }
    lua_setfield(L, -2, "area");
    /* A Scroll's: how far it's scrolled down. */
    if (r[10] >= 0) {
        lua_pushnumber(L, r[10]);
        lua_setfield(L, -2, "scroll");
    }
    return 1;
}

/* callia.focus(id): the widget with this id takes the keyboard's focus, with
   its ring, after the next build. For a widget that's replaced when chosen,
   such as one of a segmented choice's options. */
static int callia_focus(lua_State *L)
{
    Script *script = script_of(L);
    const char *id = luaL_checkstring(L, 1);
    char *copy = strdup(id);
    if (!copy)
        return luaL_error(L, "out of memory");
    free(script->focus_request);
    script->focus_request = copy;
    script->dirty = true;
    return 0;
}

/* callia.show(id): the widget with this id is scrolled into view, in every
   Scroll it's in, once it's built and laid out (a search's result, on a
   page that has only just opened). Any widget, not only one that focuses. */
static int callia_show(lua_State *L)
{
    Script *script = script_of(L);
    const char *id = luaL_checkstring(L, 1);
    char *copy = strdup(id);
    if (!copy)
        return luaL_error(L, "out of memory");
    free(script->show_request);
    script->show_request = copy;
    script->dirty = true;
    return 0;
}

char *script_take_show(Script *script)
{
    char *id = script ? script->show_request : NULL;
    if (script)
        script->show_request = NULL;
    return id;
}

char *script_take_focus(Script *script)
{
    char *id = script ? script->focus_request : NULL;
    if (script)
        script->focus_request = NULL;
    return id;
}

/* callia.quit(): an app's window closes and the app ends. Not in the shell. */
static int callia_quit(lua_State *L)
{
    not_in_binding(L, "callia.quit()");
    if (!callia_app)
        return luaL_error(L, "callia.quit(): only an app can quit");
    app_quit();
    return 0;
}

static int callia_on_message(lua_State *L)
{
    not_in_binding(L, "callia.on_message()");
    Script *script = script_of(L);
    luaL_checktype(L, 1, LUA_TFUNCTION);
    if (script->on_message != LUA_NOREF)
        luaL_unref(L, LUA_REGISTRYINDEX, script->on_message);
    lua_pushvalue(L, 1);
    script->on_message = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

static int callia_every(lua_State *L)
{
    return timer_add(L, true);
}

static int callia_after(lua_State *L)
{
    return timer_add(L, false);
}

static void timer_stop(Script *script, struct timer *timer)
{
    if (timer->function != LUA_NOREF)
        luaL_unref(script->L, LUA_REGISTRYINDEX, timer->function);
    timer->function = LUA_NOREF;
}

static int timer_stop_method(lua_State *L)
{
    struct timer_handle *handle = luaL_checkudata(L, 1, TIMER);
    Script *script = script_of(L);
    if (handle->index < script->timer_count && script->timers[handle->index].generation == handle->generation)
        timer_stop(script, &script->timers[handle->index]);
    return 0;
}

/* The clock */

/* clock.format("%H:%M"): the time, as strftime has it. A binding that reads
   it builds again when the minute changes, or the second when the format
   shows seconds. */
static int clock_format(lua_State *L)
{
    Script *script = script_of(L);
    const char *format = luaL_optstring(L, 1, "%H:%M");
    if (script->building) {
        bool seconds = false;
        for (const char *p = format; *p; ++p) {
            if (p[0] == '%' && p[1]) {
                ++p;
                if (strchr("sSTrXcs", *p))
                    seconds = true;
            }
        }
        script->watches |= seconds ? WATCH_SECOND : WATCH_MINUTE;
        scope_watch(script, seconds ? WATCH_SECOND : WATCH_MINUTE);
    }
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    char text[256];
    size_t length = strftime(text, sizeof text, format, &local);
    lua_pushlstring(L, text, length);
    return 1;
}

static int clock_time(lua_State *L)
{
    Script *script = script_of(L);
    if (script->building) {
        script->watches |= WATCH_SECOND;
        scope_watch(script, WATCH_SECOND);
    }
    lua_pushinteger(L, (lua_Integer)time(NULL));
    return 1;
}

/* The theme, read live: a binding that reads it builds again when the
   palette changes. */
static int theme_index(lua_State *L)
{
    Script *script = script_of(L);
    const char *key = luaL_checkstring(L, 2);
    script->watches |= script->building ? WATCH_THEME : WATCH_THEME_TOP;
    if (script->building)
        scope_watch(script, WATCH_THEME);
    const Theme *theme = script->theme;
    for (int i = 0; i < theme->count; ++i) {
        if (strcmp(theme->names[i], key) == 0) {
            uint32_t rgb = theme->rgb[i];
            push_color(L, (Color){(rgb >> 16 & 0xff) / 255.0f, (rgb >> 8 & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1});
            return 1;
        }
    }
    if (strcmp(key, "mode") == 0)
        lua_pushstring(L, theme->dark ? "dark" : "light");
    else if (strcmp(key, "dark") == 0)
        lua_pushboolean(L, theme->dark);
    else if (strcmp(key, "light_at") == 0)
        lua_pushstring(L, theme->light_at);
    else if (strcmp(key, "dark_at") == 0)
        lua_pushstring(L, theme->dark_at);
    else if (strcmp(key, "font") == 0)
        lua_pushstring(L, theme->font);
    else if (strcmp(key, "sans") == 0)
        lua_pushstring(L, theme->sans);
    else if (strcmp(key, "font_size") == 0)
        lua_pushnumber(L, theme->font_size);
    else if (strcmp(key, "icon_font") == 0)
        lua_pushstring(L, theme->icon_font);
    else if (strcmp(key, "glass") == 0)
        lua_pushboolean(L, theme->glass);
    else if (strcmp(key, "compositor_blur") == 0)
        lua_pushboolean(L, theme->compositor_blur);
    else if (strcmp(key, "reduced_motion") == 0)
        lua_pushboolean(L, theme->reduced_motion);
    else if (strcmp(key, "tint") == 0)
        lua_pushnumber(L, theme->tint);
    else if (strcmp(key, "blur") == 0)
        lua_pushnumber(L, theme->blur);
    else if (strcmp(key, "opacity") == 0)
        lua_pushnumber(L, theme->opacity);
    else if (strcmp(key, "roundness") == 0)
        lua_pushnumber(L, theme->roundness);
    else if (strcmp(key, "danger") == 0)
        push_color(L, (Color){(theme->danger >> 16 & 0xff) / 255.0f, (theme->danger >> 8 & 0xff) / 255.0f,
                              (theme->danger & 0xff) / 255.0f, 1});
    else
        return luaL_error(L, "the theme has no \"%s\"", key);
    return 1;
}

static int theme_newindex(lua_State *L)
{
    return luaL_error(L, "the theme can't be changed: it's the wallpaper's");
}

/* Commands */

/* Stop its process group: SIGTERM, then SIGKILL after 100 ms, so one
   that ignores it can't hold up the shell. */
static void command_stop(struct command *command)
{
    if (command->pid > 0) {
        kill(-command->pid, SIGTERM);
        bool gone = false;
        for (int i = 0; i < 20 && !gone; ++i) {
            gone = waitpid(command->pid, NULL, WNOHANG) == command->pid;
            if (!gone)
                usleep(5000);
        }
        if (!gone) {
            kill(-command->pid, SIGKILL);
            waitpid(command->pid, NULL, 0);
        }
    }
    if (command->fd >= 0)
        close(command->fd);
    command->pid = 0;
    command->fd = -1;
}

/* Start /bin/sh -c line with its output in a pipe, in its own process
   group so stopping it stops what it started. */
static bool command_start(struct command *command, double now)
{
    int pipes[2];
    if (pipe2(pipes, O_CLOEXEC) < 0)
        return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipes[0]);
        close(pipes[1]);
        return false;
    }
    if (pid == 0) {
        setpgid(0, 0);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGPIPE, SIG_DFL);
        int null = open("/dev/null", O_RDONLY);
        if (null >= 0)
            dup2(null, STDIN_FILENO);
        dup2(pipes[1], STDOUT_FILENO);
        execl("/bin/sh", "sh", "-c", command->line, (char *)NULL);
        _exit(127);
    }
    setpgid(pid, pid);
    close(pipes[1]);
    fcntl(pipes[0], F_SETFL, O_NONBLOCK);
    command->pid = pid;
    command->fd = pipes[0];
    command->length = 0;
    command->started = now;
    return true;
}

/* Push the output without its trailing newlines. */
static void push_output(lua_State *L, const char *text, size_t length)
{
    while (length && (text[length - 1] == '\n' || text[length - 1] == '\r'))
        --length;
    lua_pushlstring(L, text, length);
}

static int exec_add(lua_State *L, enum command_kind kind)
{
    not_in_binding(L, kind == COMMAND_POLL ? "exec.poll()" : "exec.watch()");
    Script *script = script_of(L);
    const char *line = luaL_checkstring(L, 1);
    double every = kind == COMMAND_POLL ? luaL_optnumber(L, 2, 5) : 0;
    if (kind == COMMAND_POLL && !(every >= 0.1 && every <= 1e7))
        return luaL_argerror(L, 2, "expected seconds from 0.1");
    /* The same command twice is one process. */
    for (size_t i = 0; i < script->command_count; ++i) {
        struct command *command = &script->commands[i];
        if (command->kind == kind && strcmp(command->line, line) == 0 && command->every == every) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, command->cell);
            return 1;
        }
    }
    if (script->command_count == MAX_COMMANDS)
        return luaL_error(L, "more than %d commands", MAX_COMMANDS);
    struct command *grown = realloc(script->commands, (script->command_count + 1) * sizeof *grown);
    if (!grown)
        return luaL_error(L, "out of memory");
    script->commands = grown;
    lua_pushnil(L);
    cell_new(L, -1);
    lua_pushvalue(L, -1);
    int cell = luaL_ref(L, LUA_REGISTRYINDEX);
    struct command *command = &grown[script->command_count++];
    *command = (struct command){.kind = kind, .line = strdup(line), .cell = cell, .every = every, .fd = -1, .backoff = 1};
    double now = now_seconds();
    if (!command->line || !command_start(command, now))
        command->next = now + 1;
    return 1;
}

/* exec.poll("cmd", seconds): a state with its output, run again every
   seconds (default 5). */
static int exec_poll(lua_State *L)
{
    return exec_add(L, COMMAND_POLL);
}

/* exec.watch("cmd"): a state with the last line a long-running command
   printed; started again when it quits. */
static int exec_watch(lua_State *L)
{
    return exec_add(L, COMMAND_WATCH);
}

/* exec.run("cmd", function(output, status)): run it once, and hand what
   it printed and how it ended (its exit status, 128 + a signal) to the
   function. */
static int exec_once(lua_State *L)
{
    Script *script = script_of(L);
    const char *line = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (script->command_count == MAX_COMMANDS)
        return luaL_error(L, "more than %d commands", MAX_COMMANDS);
    struct command *grown = realloc(script->commands, (script->command_count + 1) * sizeof *grown);
    if (!grown)
        return luaL_error(L, "out of memory");
    script->commands = grown;
    lua_pushvalue(L, 2);
    int callback = luaL_ref(L, LUA_REGISTRYINDEX);
    struct command *command = &grown[script->command_count++];
    *command = (struct command){.kind = COMMAND_ONCE, .line = strdup(line), .cell = LUA_NOREF, .fd = -1,
                                .callback = callback};
    if (!command->line || !command_start(command, now_seconds()))
        return luaL_error(L, "can't start a process: %s", strerror(errno));
    return 0;
}

/* exec.run("cmd"): start it and forget it. */
static int exec_run(lua_State *L)
{
    not_in_binding(L, "exec.run()");
    if (lua_gettop(L) >= 2 && !lua_isnil(L, 2))
        return exec_once(L);
    const char *line = luaL_checkstring(L, 1);
    pid_t pid = fork();
    if (pid < 0)
        return luaL_error(L, "can't start a process: %s", strerror(errno));
    if (pid == 0) {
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
            dup2(null, STDOUT_FILENO);
        }
        execl("/bin/sh", "sh", "-c", line, (char *)NULL);
        _exit(127);
    }
    waitpid(pid, NULL, 0);
    return 0;
}

static void command_read(Script *script, struct command *command, double now)
{
    for (;;) {
        char buffer[4096];
        ssize_t got = read(command->fd, buffer, sizeof buffer);
        if (got < 0 && (errno == EAGAIN || errno == EINTR))
            return;
        if (got <= 0) {
            /* It finished, or quit. */
            if (command->kind == COMMAND_ONCE) {
                /* Its output closed: wait a moment for it to end, for its status. */
                int status = 0, code = -1;
                pid_t pid = command->pid;
                for (int i = 0; i < 40 && code < 0; ++i) {
                    if (waitpid(pid, &status, WNOHANG) == pid)
                        code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
                    else
                        usleep(5000);
                }
                if (code >= 0)
                    command->pid = 0; /* Reaped: nothing for command_stop to stop. */
                command_stop(command);
                command->done = true;
                int callback = command->callback;
                command->callback = LUA_NOREF;
                lua_State *L = script->L;
                lua_rawgeti(L, LUA_REGISTRYINDEX, callback);
                luaL_unref(L, LUA_REGISTRYINDEX, callback);
                push_output(L, command->output ? command->output : "", command->length);
                lua_pushinteger(L, code);
                /* It may run commands: this one's pointer may move, so it's not used again. */
                call_callback(script, 2);
                return;
            }
            if (command->kind == COMMAND_POLL) {
                push_output(script->L, command->output ? command->output : "", command->length);
                cell_set(script, command->cell);
                command->next = now + command->every;
            } else {
                command->backoff = now - command->started > 10 ? 1 : fmin(command->backoff * 2, 30);
                command->next = now + command->backoff;
            }
            command_stop(command);
            return;
        }
        if (command->length + (size_t)got > OUTPUT_BYTES) {
            command->length = 0; /* Too much: keep only what comes next. */
            if ((size_t)got > OUTPUT_BYTES)
                continue;
        }
        if (!command->output) {
            command->output = malloc(OUTPUT_BYTES);
            if (!command->output)
                return;
        }
        memcpy(command->output + command->length, buffer, (size_t)got);
        command->length += (size_t)got;
        if (command->kind == COMMAND_WATCH) {
            /* Each whole line replaces the value. */
            char *last = NULL;
            for (size_t i = 0; i < command->length; ++i) {
                if (command->output[i] == '\n')
                    last = command->output + i;
            }
            if (last) {
                char *start = last;
                while (start > command->output && start[-1] != '\n')
                    --start;
                push_output(script->L, start, (size_t)(last - start));
                cell_set(script, command->cell);
                size_t rest = command->length - (size_t)(last + 1 - command->output);
                memmove(command->output, last + 1, rest);
                command->length = rest;
            }
        }
    }
}

/* files.read(path): a state with the file's text, nil when it's missing;
   read again when the file changes. */
static void file_reread(Script *script, struct watched_file *file)
{
    lua_State *L = script->L;
    FILE *stream = fopen(file->path, "rb");
    if (!stream) {
        lua_pushnil(L);
        return;
    }
    char *text = malloc(FILE_BYTES);
    size_t length = text ? fread(text, 1, FILE_BYTES, stream) : 0;
    fclose(stream);
    if (text)
        lua_pushlstring(L, text, length);
    else
        lua_pushnil(L);
    free(text);
}

/* fonts.families([ "mono" ]): the installed font families, sorted, each
   once; with "mono", the monospaced ones. Asked of fontconfig once. */
struct families {
    char **names;
    int count;
    bool read;
};

static int family_order(const void *a, const void *b)
{
    int order = strcasecmp(*(char *const *)a, *(char *const *)b);
    return order ? order : strcmp(*(char *const *)a, *(char *const *)b);
}

static void families_read(struct families *list, bool mono)
{
    list->read = true;
    if (!FcInit())
        return;
    FcPattern *pattern = mono ? FcPatternBuild(NULL, FC_SPACING, FcTypeInteger, FC_MONO, (char *)NULL) : FcPatternCreate();
    FcObjectSet *objects = FcObjectSetBuild(FC_FAMILY, (char *)NULL);
    FcFontSet *set = pattern && objects ? FcFontList(NULL, pattern, objects) : NULL;
    for (int i = 0; set && i < set->nfont; ++i) {
        FcChar8 *family;
        if (FcPatternGetString(set->fonts[i], FC_FAMILY, 0, &family) != FcResultMatch || !family[0] || family[0] == '.')
            continue;
        char **grown = realloc(list->names, sizeof *grown * (size_t)(list->count + 1));
        char *name = strdup((const char *)family);
        if (!grown || !name) {
            if (grown)
                list->names = grown;
            free(name);
            break;
        }
        list->names = grown;
        list->names[list->count++] = name;
    }
    if (list->count)
        qsort(list->names, (size_t)list->count, sizeof *list->names, family_order);
    int kept = 0; /* The same family in another style: once. */
    for (int i = 0; i < list->count; ++i) {
        if (kept && strcmp(list->names[kept - 1], list->names[i]) == 0)
            free(list->names[i]);
        else
            list->names[kept++] = list->names[i];
    }
    list->count = kept;
    if (set)
        FcFontSetDestroy(set);
    if (objects)
        FcObjectSetDestroy(objects);
    if (pattern)
        FcPatternDestroy(pattern);
}

static int fonts_families(lua_State *L)
{
    static struct families all, mono;
    const char *kind = luaL_optstring(L, 1, NULL);
    if (kind && strcmp(kind, "mono") != 0)
        return luaL_error(L, "fonts.families(kind): kind is nil or \"mono\"");
    struct families *list = kind ? &mono : &all;
    if (!list->read)
        families_read(list, kind != NULL);
    lua_createtable(L, list->count, 0);
    for (int i = 0; i < list->count; ++i) {
        lua_pushstring(L, list->names[i]);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

static int files_read(lua_State *L)
{
    not_in_binding(L, "files.read()");
    Script *script = script_of(L);
    const char *given = luaL_checkstring(L, 1);
    char *path = desk_expand_home(given);
    if (!path)
        return luaL_error(L, "can't expand %s", given);
    for (size_t i = 0; i < script->file_count; ++i) {
        if (strcmp(script->files[i].path, path) == 0) {
            free(path);
            lua_rawgeti(L, LUA_REGISTRYINDEX, script->files[i].cell);
            return 1;
        }
    }
    if (script->file_count == MAX_FILES) {
        free(path);
        return luaL_error(L, "more than %d files", MAX_FILES);
    }
    struct watched_file *grown = realloc(script->files, (script->file_count + 1) * sizeof *grown);
    if (!grown) {
        free(path);
        return luaL_error(L, "out of memory");
    }
    script->files = grown;
    struct watched_file *file = &grown[script->file_count++];
    *file = (struct watched_file){.path = path, .watch = {.fd = -1}};
    desk_watch_open(&file->watch, path);
    file_reread(script, file);
    cell_new(L, -1);
    lua_pushvalue(L, -1);
    file->cell = luaL_ref(L, LUA_REGISTRYINDEX);
    return 1;
}

/* Animations: spring { stiffness, damping } and ease { duration, curve }. */

static int anim_spring(lua_State *L)
{
    lua_settop(L, 1);
    if (lua_isnil(L, 1))
        lua_newtable(L);
    luaL_checktype(L, -1, LUA_TTABLE);
    lua_pushliteral(L, "spring");
    lua_setfield(L, -2, "__anim");
    return 1;
}

static int anim_ease(lua_State *L)
{
    lua_settop(L, 1);
    if (lua_type(L, 1) == LUA_TNUMBER) {
        lua_createtable(L, 0, 2);
        lua_pushvalue(L, 1);
        lua_setfield(L, -2, "duration");
    } else if (lua_isnil(L, 1)) {
        lua_newtable(L);
    }
    luaL_checktype(L, -1, LUA_TTABLE);
    lua_pushliteral(L, "ease");
    lua_setfield(L, -2, "__anim");
    return 1;
}

/* screen.name: the output the current build is for, nil for the focused
   one; screen.width and .height what callia's bars leave of it, in logical
   pixels (nil when not known, or outside a build). */
static int screen_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    if (strcmp(key, "name") == 0) {
        lua_pushstring(L, script_screen(L));
        return 1;
    }
    if (strcmp(key, "covered") == 0) { /* A Layer with cover: a window over it. */
        Script *script = script_of(L);
        script_reads(L, WATCH_SCREEN);
        const BuildContext *c = script->building ? script->context : NULL;
        if (!c || c->covered < 0)
            lua_pushnil(L);
        else
            lua_pushboolean(L, c->covered);
        return 1;
    }
    bool offset = strcmp(key, "x") == 0 || strcmp(key, "y") == 0;
    bool whole = strcmp(key, "output_width") == 0 || strcmp(key, "output_height") == 0;
    if (!offset && !whole && strcmp(key, "width") != 0 && strcmp(key, "height") != 0)
        return luaL_error(L, "screen has .name, .x, .y, .width, .height, .output_width, .output_height and .covered, not .%s",
                          key);
    Script *script = script_of(L);
    script_reads(L, WATCH_SCREEN);
    const BuildContext *c = script->building ? script->context : NULL;
    if (!c || c->screen_width <= 0) {
        lua_pushnil(L);
        return 1;
    }
    if (whole) {
        lua_pushinteger(L, key[7] == 'w' ? c->output_width : c->output_height);
        return 1;
    }
    lua_pushinteger(L, key[0] == 'w' ? c->screen_width : key[0] == 'h' ? c->screen_height
                       : key[0] == 'x' ? c->screen_x : c->screen_y);
    return 1;
}

void script_reads(lua_State *L, unsigned what)
{
    Script *script = script_of(L);
    if (script->building) {
        script->watches |= what;
        scope_watch(script, what);
    }
    if (script->tracking)
        script->tracked |= what;
}

const char *script_screen(lua_State *L)
{
    Script *script = script_of(L);
    return script->building && script->context ? script->context->screen : NULL;
}

void script_no_binding(lua_State *L, const char *what)
{
    if (script_of(L)->building)
        luaL_error(L, "%s in a binding would run on every change: call it from on_click, a timer or another "
                      "callback",
                   what);
}

static void set_function(lua_State *L, const char *name, lua_CFunction function)
{
    lua_pushcfunction(L, function);
    lua_setfield(L, -2, name);
}

/* The shipped modules, from lib/: require "ui". */
static const struct {
    const char *name;
    const unsigned char *bytes;
    size_t size;
} modules[] = {
#include "lib-modules.h"
};

/* require's searcher for the shipped modules, after DIRECTORY/lib's own
   files: one there of the same name is used instead. */
static int module_search(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    char file[160];
    snprintf(file, sizeof file, "%s.lua", name);
    /* files.sidebar is lib/files/sidebar.lua, as package.path finds it. */
    for (char *dot = file; (dot = strchr(dot, '.')) && dot < file + strlen(file) - 4; ++dot)
        *dot = '/';
    for (size_t i = 0; i < sizeof modules / sizeof *modules; ++i) {
        if (strcmp(modules[i].name, file) != 0)
            continue;
        char chunk[176];
        snprintf(chunk, sizeof chunk, "=%s", file);
        if (luaL_loadbufferx(L, (const char *)modules[i].bytes, modules[i].size, chunk, "t") != LUA_OK)
            return lua_error(L);
        lua_pushstring(L, file);
        return 2;
    }
    lua_pushfstring(L, "no shipped module '%s'", name);
    return 1;
}

/* require finds DIRECTORY/lib/NAME.lua, then the shipped NAME; no C
   modules and none of the system's. */
static void open_modules(lua_State *L)
{
    lua_getglobal(L, "package");
    if (callia_lib_directory)
        lua_pushfstring(L, "%s/?.lua", callia_lib_directory);
    else
        lua_pushliteral(L, "");
    lua_setfield(L, -2, "path");
    lua_pushliteral(L, "");
    lua_setfield(L, -2, "cpath");
    lua_getfield(L, -1, "searchers");
    /* 1 preload, 2 package.path; 3 the shipped ones in place of C's. */
    lua_pushcfunction(L, module_search);
    lua_rawseti(L, -2, 3);
    lua_pushnil(L);
    lua_rawseti(L, -2, 4);
    lua_pop(L, 2);
}

/* The greeter's require: the theme's own lib/NAME.lua, then the shipped
   modules that need nothing the sandbox lacks. No paths, no C, no
   bytecode: a name is letters, digits and _, parts joined by dots. */
static int sandbox_require(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    size_t length = strlen(name);
    bool valid = length > 0 && length < 100 && name[0] != '.' && name[length - 1] != '.';
    for (size_t i = 0; valid && i < length; ++i)
        valid = isalnum((unsigned char)name[i]) || name[i] == '_' || (name[i] == '.' && name[i + 1] != '.');
    if (!valid)
        return luaL_error(L, "require: '%s' isn't a module's name", name);
    lua_getfield(L, LUA_REGISTRYINDEX, "callia.sandbox.loaded");
    lua_getfield(L, -1, name);
    if (!lua_isnil(L, -1))
        return 1;
    lua_pop(L, 1);
    char file[128], chunk[160];
    snprintf(file, sizeof file, "%s.lua", name);
    for (char *p = file; *p && strcmp(p, ".lua") != 0; ++p)
        if (*p == '.')
            *p = '/';
    char *source = NULL;
    size_t size = 0;
    if (callia_lib_directory) {
        char path[4096], why[256];
        snprintf(path, sizeof path, "%s/%s", callia_lib_directory, file);
        source = script_read(path, &size, why, sizeof why);
    }
    int status;
    if (source) {
        snprintf(chunk, sizeof chunk, "=lib/%s", file);
        status = luaL_loadbufferx(L, source, size, chunk, "t");
        free(source);
    } else {
        size_t i = 0;
        while (i < sizeof modules / sizeof *modules &&
               (strcmp(modules[i].name, file) != 0 || strcmp(file, "conf.lua") == 0)) /* conf reads files. */
            ++i;
        if (i == sizeof modules / sizeof *modules)
            return luaL_error(L, "require: no module '%s' in the theme's lib/ or among callia's", name);
        snprintf(chunk, sizeof chunk, "=%s", file);
        status = luaL_loadbufferx(L, (const char *)modules[i].bytes, modules[i].size, chunk, "t");
    }
    if (status != LUA_OK)
        return lua_error(L);
    lua_pushstring(L, name);
    lua_call(L, 1, 1);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, true);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, name);
    return 1;
}

/* load, as Lua's but for text only: bytecode can break out of any sandbox. */
static int sandbox_load(lua_State *L)
{
    int top = lua_gettop(L);
    int count = top >= 4 ? 4 : 3; /* An env given, even nil, is passed on; none isn't. */
    lua_pushvalue(L, lua_upvalueindex(1));
    for (int i = 1; i <= count; ++i) {
        if (i == 3)
            lua_pushliteral(L, "t");
        else if (i <= top)
            lua_pushvalue(L, i);
        else
            lua_pushnil(L);
    }
    lua_call(L, count, LUA_MULTRET);
    return lua_gettop(L) - top;
}

/* A login theme's libraries: Lua's own without io, os (but its clock),
   debug, package and the ways of loading files or bytecode. */
static void open_sandbox(lua_State *L)
{
    static const luaL_Reg libraries[] = {
        {LUA_GNAME, luaopen_base},         {LUA_STRLIBNAME, luaopen_string}, {LUA_TABLIBNAME, luaopen_table},
        {LUA_MATHLIBNAME, luaopen_math},   {LUA_UTF8LIBNAME, luaopen_utf8},  {LUA_COLIBNAME, luaopen_coroutine},
    };
    for (size_t i = 0; i < sizeof libraries / sizeof *libraries; ++i) {
        luaL_requiref(L, libraries[i].name, libraries[i].func, 1);
        lua_pop(L, 1);
    }
    luaL_requiref(L, LUA_OSLIBNAME, luaopen_os, 0);
    lua_newtable(L);
    static const char *const clock_names[] = {"time", "date", "clock", "difftime"};
    for (size_t i = 0; i < sizeof clock_names / sizeof *clock_names; ++i) {
        lua_getfield(L, -2, clock_names[i]);
        lua_setfield(L, -2, clock_names[i]);
    }
    lua_setglobal(L, "os");
    lua_pop(L, 1);
    static const char *const removed[] = {"dofile", "loadfile", "require"};
    for (size_t i = 0; i < sizeof removed / sizeof *removed; ++i) {
        lua_pushnil(L);
        lua_setglobal(L, removed[i]);
    }
    lua_getglobal(L, "string");
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);
    lua_getglobal(L, "load");
    lua_pushcclosure(L, sandbox_load, 1);
    lua_setglobal(L, "load");
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "callia.sandbox.loaded");
    lua_pushcfunction(L, sandbox_require);
    lua_setglobal(L, "require");
}

static void open_environment(Script *script)
{
    lua_State *L = script->L;
    if (callia_greeter) {
        open_sandbox(L);
    } else {
        luaL_openlibs(L);
        open_modules(L);
        if (callia_app)
            fs_preload(L);
    }
    for (size_t i = 0; i < sizeof widget_names / sizeof *widget_names; ++i) {
        lua_pushstring(L, widget_names[i]);
        lua_pushcclosure(L, widget_new, 1);
        lua_setglobal(L, widget_names[i]);
    }

    luaL_newmetatable(L, CELL);
    set_function(L, "__index", cell_index);
    set_function(L, "__newindex", cell_newindex);
    set_function(L, "__gc", cell_gc);
    set_function(L, "__tostring", cell_tostring);
    lua_pop(L, 1);
    luaL_newmetatable(L, TIMER);
    lua_newtable(L);
    set_function(L, "stop", timer_stop_method);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    lua_newtable(L);
    set_function(L, "log", callia_log);
    set_function(L, "alpha", callia_alpha);
    set_function(L, "scheme", callia_scheme);
    set_function(L, "mix", callia_mix);
    set_function(L, "keep", callia_keep);
    set_function(L, "every", callia_every);
    set_function(L, "after", callia_after);
    set_function(L, "on_change", callia_on_change);
    if (!callia_greeter) { /* Nothing a theme could reach other programs or files by. */
        set_function(L, "on_message", callia_on_message);
        set_function(L, "send", callia_send);
        set_function(L, "quit", callia_quit);
    }
    set_function(L, "focus", callia_focus);
    set_function(L, "show", callia_show);
    set_function(L, "bounds", callia_bounds);
    if (callia_config_directory && !callia_greeter) {
        lua_pushstring(L, callia_config_directory);
        lua_setfield(L, -2, "directory");
    }
    lua_pushliteral(L, CALLIA_VERSION);
    lua_setfield(L, -2, "version");
    lua_createtable(L, callia_app_arg_count, 0);
    for (int i = 0; i < callia_app_arg_count; ++i) {
        lua_pushstring(L, callia_app_args[i]);
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "args");
    lua_setglobal(L, "callia");

    lua_pushcfunction(L, callia_log);
    lua_setglobal(L, "print");
    lua_pushcfunction(L, state_new);
    lua_setglobal(L, "state");
    lua_pushcfunction(L, anim_spring);
    lua_setglobal(L, "spring");
    lua_pushcfunction(L, anim_ease);
    lua_setglobal(L, "ease");

    lua_newtable(L);
    set_function(L, "format", clock_format);
    set_function(L, "time", clock_time);
    lua_setglobal(L, "clock");

    if (!callia_greeter) {
        lua_newtable(L);
        set_function(L, "poll", exec_poll);
        set_function(L, "watch", exec_watch);
        set_function(L, "run", exec_run);
        lua_setglobal(L, "exec");

        lua_newtable(L);
        set_function(L, "read", files_read);
        lua_setglobal(L, "files");
    }

    lua_newtable(L);
    set_function(L, "families", fonts_families);
    lua_setglobal(L, "fonts");

    lua_newtable(L);
    lua_newtable(L);
    set_function(L, "__index", theme_index);
    set_function(L, "__newindex", theme_newindex);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "theme");

    lua_newtable(L);
    lua_newtable(L);
    set_function(L, "__index", screen_index);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "screen");

    lua_newtable(L);
    lua_rawsetp(L, LUA_REGISTRYINDEX, &handlers_key);

    if (callia_greeter) {
        battery_lua(L);
        greeter_lua(L);
    } else {
        services_lua(L);
    }
}

/* Reading the returned tables */

__attribute__((noreturn, format(printf, 3, 4))) static void fail(Script *script, const char *key,
                                                               const char *format, ...)
{
    lua_State *L = script->L;
    luaL_Buffer buffer;
    luaL_buffinit(L, &buffer);
    for (int i = 0; i <= script->depth && i <= MAX_DEPTH; ++i) {
        if (i > 0)
            luaL_addstring(&buffer, " > ");
        luaL_addstring(&buffer, script->path[i]);
    }
    if (key) {
        luaL_addstring(&buffer, ": ");
        luaL_addstring(&buffer, key);
    }
    luaL_addstring(&buffer, ": ");
    va_list arguments;
    va_start(arguments, format);
    char message[256];
    vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);
    luaL_addstring(&buffer, message);
    luaL_pushresult(&buffer);
    lua_error(L);
    abort(); /* lua_error doesn't return. */
}

/* Push t[key]; a function is a binding: called, and its result used. */
static int field(Script *script, int table, const char *key)
{
    lua_State *L = script->L;
    lua_getfield(L, table, key);
    if (lua_type(L, -1) == LUA_TFUNCTION)
        lua_call(L, 0, 1);
    return lua_type(L, -1);
}

static float number_value(Script *script, const char *key, float low, float high)
{
    float value = (float)lua_tonumber(script->L, -1);
    if (!(value >= low && value <= high))
        fail(script, key, "%g is out of range (%g to %g)", value, low, high);
    return value;
}

static float number_field(Script *script, int table, const char *key, float fallback, float low, float high)
{
    lua_State *L = script->L;
    int type = field(script, table, key);
    float value = fallback;
    if (type == LUA_TNUMBER)
        value = number_value(script, key, low, high);
    else if (type != LUA_TNIL)
        fail(script, key, "expected a number, got %s", lua_typename(L, type));
    lua_pop(L, 1);
    return value;
}

static bool bool_field(Script *script, int table, const char *key, bool fallback)
{
    lua_State *L = script->L;
    int type = field(script, table, key);
    bool value = fallback;
    if (type == LUA_TBOOLEAN)
        value = lua_toboolean(L, -1);
    else if (type != LUA_TNIL)
        fail(script, key, "expected true or false, got %s", lua_typename(L, type));
    lua_pop(L, 1);
    return value;
}

static const char *string_field(Script *script, int table, const char *key, const char *fallback)
{
    lua_State *L = script->L;
    int type = field(script, table, key);
    const char *value = fallback;
    if (type == LUA_TSTRING || type == LUA_TNUMBER)
        value = tree_strdup(script->tree, lua_tostring(L, -1));
    else if (type != LUA_TNIL)
        fail(script, key, "expected a string, got %s", lua_typename(L, type));
    lua_pop(L, 1);
    if (value == NULL)
        fail(script, key, "out of memory");
    return value;
}

static Color color_value(Script *script, const char *key)
{
    lua_State *L = script->L;
    Color color;
    if (!check_color(L, -1, &color)) {
        if (lua_type(L, -1) == LUA_TSTRING)
            fail(script, key, "\"%s\" isn't a color: use \"#rrggbb\" or \"#rrggbbaa\"", lua_tostring(L, -1));
        fail(script, key, "expected a color such as \"#1e1e2e\", got %s", luaL_typename(L, -1));
    }
    return color;
}

static bool color_field(Script *script, int table, const char *key, Color *color)
{
    lua_State *L = script->L;
    if (field(script, table, key) == LUA_TNIL) {
        lua_pop(L, 1);
        return false;
    }
    *color = color_value(script, key);
    lua_pop(L, 1);
    return true;
}

/* A number, or a table of up to four, as in CSS: {all}, {vertical,
   horizontal}, {top, horizontal, bottom}, {top, right, bottom, left}. */
static void sides_value(Script *script, const char *key, float out[4], float high)
{
    lua_State *L = script->L;
    int type = lua_type(L, -1);
    if (type == LUA_TNUMBER) {
        float value = number_value(script, key, 0, high);
        out[0] = out[1] = out[2] = out[3] = value;
    } else if (type == LUA_TTABLE) {
        int count = (int)lua_rawlen(L, -1);
        if (count < 1 || count > 4)
            fail(script, key, "expected 1 to 4 numbers, got %d", count);
        float v[4];
        for (int i = 0; i < count; ++i) {
            if (lua_rawgeti(L, -1, i + 1) != LUA_TNUMBER)
                fail(script, key, "expected numbers");
            v[i] = number_value(script, key, 0, high);
            lua_pop(L, 1);
        }
        static const int pick[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
        for (int i = 0; i < 4; ++i)
            out[i] = v[pick[count - 1][i]];
    } else if (type != LUA_TNIL) {
        fail(script, key, "expected a number or a table of numbers, got %s", lua_typename(L, type));
    }
}

static void sides_field(Script *script, int table, const char *key, float out[4], float high)
{
    field(script, table, key);
    sides_value(script, key, out, high);
    lua_pop(script->L, 1);
}

static int choice_field(Script *script, int table, const char *key, const char *const *names, const int *values,
                        int count, int fallback)
{
    lua_State *L = script->L;
    int type = field(script, table, key);
    int value = fallback;
    if (type == LUA_TSTRING) {
        const char *text = lua_tostring(L, -1);
        int i = 0;
        while (i < count && strcmp(names[i], text) != 0)
            ++i;
        if (i == count) {
            char list[200] = "";
            for (int j = 0; j < count; ++j) {
                strncat(list, j ? ", " : "", sizeof list - strlen(list) - 1);
                strncat(list, names[j], sizeof list - strlen(list) - 1);
            }
            fail(script, key, "\"%s\" isn't one of %s", text, list);
        }
        value = values[i];
    } else if (type != LUA_TNIL) {
        fail(script, key, "expected a string, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
    return value;
}

static const char *const align_names[] = {"start", "center", "end", "stretch"};
static const int align_values[] = {ALIGN_START, ALIGN_CENTER, ALIGN_END, ALIGN_STRETCH};
static const char *const justify_names[] = {"start", "center", "end", "between"};
static const int justify_values[] = {ALIGN_START, ALIGN_CENTER, ALIGN_END, ALIGN_BETWEEN};

/* Each widget's properties, to catch misspelled ones. */
static const char *const common_keys[] = {
    "id", "width", "height", "min_width", "min_height", "max_width", "max_height", "grow", "padding", "gap",
    "align", "justify", "self", "background", "gradient", "radius", "border", "border_color", "opacity", "clip",
    "shadow", "translate_x", "translate_y", "scale", "rotation", "skew_x", "skew_y", "tilt", "perspective",
    "reveal", "reveal_x", "reveal_y", "origin_x", "origin_y", "animate", "enter", "exit", "on_click",
    "on_scroll", "on_hover", "on_motion", "on_press", "on_release", "on_key", "on_mods", "on_drag", "cursor", "hovered", "pressed",
    "shape", "border_dash", "travel", "ring", "ring_color", NULL};
static const char *const text_keys[] = {"text",   "font",  "size",      "color",      "bold",    "italic",
                                        "weight", "stretch", "round",   "axes",       "markup",     "wrap",    "max_lines",
                                        "link_color", "on_link", "marquee", NULL};
static const char *const icon_keys[] = {"icon", "font", "size", "color", "weight", "fill", NULL};

/* Material Symbols by name, sorted as strcmp sorts. */
static const struct symbol {
    const char *name;
    uint32_t code;
} symbols[] = {
#include "symbols.h"
};

static int symbol_compare(const void *key, const void *entry)
{
    return strcmp(key, ((const struct symbol *)entry)->name);
}

/* An Icon's text: a Material Symbol's name ("wifi", "battery_5_bar") as its
   character, anything else (a character itself) as it is. NULL for a name
   that isn't one. */
static const char *icon_text(Script *script, const char *text)
{
    size_t length = strlen(text);
    if (length < 2)
        return text;
    for (const char *c = text; *c; ++c) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_'))
            return text;
    }
    const struct symbol *found = bsearch(text, symbols, sizeof symbols / sizeof *symbols, sizeof *symbols,
                                         symbol_compare);
    if (!found)
        return NULL;
    char utf8[5] = {0};
    uint32_t c = found->code;
    if (c < 0x10000) {
        utf8[0] = (char)(0xe0 | c >> 12), utf8[1] = (char)(0x80 | (c >> 6 & 0x3f)), utf8[2] = (char)(0x80 | (c & 0x3f));
    } else {
        utf8[0] = (char)(0xf0 | c >> 18), utf8[1] = (char)(0x80 | (c >> 12 & 0x3f));
        utf8[2] = (char)(0x80 | (c >> 6 & 0x3f)), utf8[3] = (char)(0x80 | (c & 0x3f));
    }
    return tree_strdup(script->tree, utf8);
}
static const char *const image_keys[] = {"path", "fit", "previous", "map", "progress", "transition", NULL};
static const char *const input_keys[] = {"value", "placeholder", "font", "size", "color", "placeholder_color",
                                         "selection_color", "cursor_color", "on_change", "on_submit", "focus",
                                         "secret", "select", NULL};
static const char *const scroll_keys[] = {"follow", "scrollbar", "items", "row", "key", "row_height", "start", "fade", NULL};
static const char *const popup_keys[] = {"place", "offset", "along", "on_close", "passive", "hover", NULL};
static const char *const arc_keys[] = {"from", "to", "thickness", "color", "track", "amplitude", "waves", "speed", NULL};
static const char *const wave_keys[] = {"progress", "thickness", "color", "track", "amplitude", "wavelength", "speed", NULL};
static const char *const layer_keys[] = {"layer", "anchor", "margin", "exclusive", "output",
                                         "namespace", "visible", "input", "keyboard", "cover", NULL};
static const char *const window_keys[] = {"title", "app_id", "size", "min_size", "visible", NULL};

static bool listed(const char *const *keys, const char *key)
{
    for (; keys && *keys; ++keys) {
        if (strcmp(*keys, key) == 0)
            return true;
    }
    return false;
}

static void check_keys(Script *script, int table, const char *const *extra)
{
    lua_State *L = script->L;
    lua_pushnil(L);
    while (lua_next(L, table)) {
        lua_pop(L, 1);
        if (lua_type(L, -1) == LUA_TSTRING) {
            const char *key = lua_tostring(L, -1);
            if (strcmp(key, "__widget") != 0 && !listed(common_keys, key) && !listed(extra, key))
                fail(script, NULL, "unknown property \"%s\"", key);
        } else if (!lua_isinteger(L, -1)) {
            fail(script, NULL, "unexpected key of type %s", luaL_typename(L, -1));
        }
    }
}

static int prop_index(const char *name)
{
    for (int i = 0; i < PROP_COUNT; ++i) {
        if (strcmp(prop_names[i], name) == 0)
            return i;
    }
    return -1;
}

static bool prop_is_color(int prop)
{
    return prop == PROP_BACKGROUND || prop == PROP_COLOR || prop == PROP_BORDER_COLOR || prop == PROP_RING_COLOR;
}

/* The cubic-bezier control points of the named curves. */
static bool curve_named(const char *name, float out[4])
{
    static const struct {
        const char *name;
        float points[4];
    } curves[] = {
        {"linear", {0, 0, 1, 1}},         {"in", {0.32f, 0, 0.67f, 0}},      {"out", {0.33f, 1, 0.68f, 1}},
        {"in-out", {0.65f, 0, 0.35f, 1}}, {"out-expo", {0.16f, 1, 0.3f, 1}}, {"out-back", {0.34f, 1.56f, 0.64f, 1}},
    };
    for (size_t i = 0; i < sizeof curves / sizeof *curves; ++i) {
        if (strcmp(curves[i].name, name) == 0) {
            memcpy(out, curves[i].points, sizeof curves[i].points);
            return true;
        }
    }
    return false;
}

/* spring { … }, ease { … } or true (a spring) on top of the stack. */
static AnimSpec spec_value(Script *script, const char *key)
{
    lua_State *L = script->L;
    AnimSpec spec = {.kind = ANIM_SPRING, .stiffness = 300, .damping = 30};
    if (lua_type(L, -1) == LUA_TBOOLEAN) {
        if (!lua_toboolean(L, -1))
            spec.kind = ANIM_NONE;
        return spec;
    }
    if (lua_type(L, -1) != LUA_TTABLE)
        fail(script, key, "expected spring { ... }, ease { ... } or true, got %s", luaL_typename(L, -1));
    int t = lua_gettop(L);
    lua_getfield(L, t, "__anim");
    const char *kind = lua_tostring(L, -1);
    if (!kind)
        fail(script, key, "expected spring { ... } or ease { ... }");
    bool ease = strcmp(kind, "ease") == 0;
    lua_pop(L, 1);
    if (ease) {
        spec.kind = ANIM_EASE;
        spec.duration = number_field(script, t, "duration", 0.25f, 0, 60);
        spec.delay = number_field(script, t, "delay", 0, 0, 10);
        curve_named("out", spec.bezier);
        int type = field(script, t, "curve");
        if (type == LUA_TSTRING) {
            if (!curve_named(lua_tostring(L, -1), spec.bezier))
                fail(script, key, "\"%s\" isn't a curve: linear, in, out, in-out, out-expo, out-back, or { x1, y1, "
                                  "x2, y2 }",
                     lua_tostring(L, -1));
        } else if (type == LUA_TTABLE) {
            if (lua_rawlen(L, -1) != 4)
                fail(script, key, "a curve is four numbers, as in CSS's cubic-bezier");
            for (int i = 0; i < 4; ++i) {
                lua_rawgeti(L, -1, i + 1);
                spec.bezier[i] = number_value(script, key, -10, 10);
                lua_pop(L, 1);
            }
            if (spec.bezier[0] < 0 || spec.bezier[0] > 1 || spec.bezier[2] < 0 || spec.bezier[2] > 1)
                fail(script, key, "a curve's x values are from 0 to 1");
        } else if (type != LUA_TNIL) {
            fail(script, key, "expected a curve's name or four numbers");
        }
        lua_pop(L, 1);
    } else {
        spec.stiffness = number_field(script, t, "stiffness", 300, 1, 10000);
        spec.damping = number_field(script, t, "damping", 30, 0, 1000);
        spec.delay = number_field(script, t, "delay", 0, 0, 10);
    }
    return spec;
}

/* The value of prop in the table on top, into out[4]. */
static int shape_value(Script *script, const char *key)
{
    const char *name = lua_type(script->L, -1) == LUA_TSTRING ? lua_tostring(script->L, -1) : NULL;
    int index = name ? shape_index(name) : -1;
    if (index < 0) {
        char list[512] = "";
        size_t n = 0;
        for (int i = 0; i < shape_count && n < sizeof list; ++i)
            n += (size_t)snprintf(list + n, sizeof list - n, "%s%s", i ? ", " : "", shapes[i].name);
        fail(script, key, "a shape is one of %s", list);
    }
    return index;
}

static void prop_value(Script *script, const char *key, int prop, float out[4])
{
    if (prop == PROP_SHAPE) {
        float index = (float)shape_value(script, key);
        out[0] = out[1] = index, out[2] = 1, out[3] = 0;
    } else if (prop_is_color(prop)) {
        Color color = color_value(script, key);
        out[0] = color.r, out[1] = color.g, out[2] = color.b, out[3] = color.a;
    } else if (prop == PROP_RADIUS) {
        sides_value(script, key, out, 4096);
    } else if (lua_type(script->L, -1) == LUA_TNUMBER) {
        out[0] = number_value(script, key, -16384, 16384);
    } else {
        fail(script, key, "%s takes a number", prop_names[prop]);
    }
}

/* enter = { opacity = 0, translate_y = -10 }, and the same for exit. */
static void moves_field(Script *script, int t, const char *key, NodeAnim *anim, bool enter)
{
    lua_State *L = script->L;
    int type = field(script, t, key);
    if (type == LUA_TTABLE) {
        int moves = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, moves)) {
            const char *name = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : NULL;
            int prop = name ? prop_index(name) : -1;
            if (prop < 0)
                fail(script, key, "%s isn't something that animates", name ? name : "a number");
            prop_value(script, key, prop, enter ? anim->enter[prop] : anim->exit[prop]);
            if (enter)
                anim->has_enter |= 1u << prop;
            else
                anim->has_exit |= 1u << prop;
            lua_pop(L, 1);
        }
    } else if (type != LUA_TNIL) {
        fail(script, key, "expected a table such as { opacity = 0 }, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
}

static void read_anim(Script *script, int t, Node *node)
{
    lua_State *L = script->L;
    lua_getfield(L, t, "animate");
    bool animate = !lua_isnil(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, t, "enter");
    bool enter = !lua_isnil(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, t, "exit");
    bool exit = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (!animate && !enter && !exit)
        return;
    NodeAnim *anim = tree_alloc(script->tree, sizeof *anim);
    if (!anim)
        fail(script, NULL, "out of memory");
    int type = field(script, t, "animate");
    bool all = type == LUA_TBOOLEAN;
    if (type == LUA_TTABLE) {
        lua_getfield(L, -1, "__anim");
        all = !lua_isnil(L, -1);
        lua_pop(L, 1);
    }
    if (all) {
        /* animate = spring {}: every property. */
        AnimSpec spec = spec_value(script, "animate");
        for (int i = 0; i < PROP_COUNT; ++i)
            anim->spec[i] = spec;
    } else if (type == LUA_TTABLE) {
        int specs = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, specs)) {
            const char *name = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : NULL;
            if (name && strcmp(name, "position") == 0) {
                /* Not a property: sliding to a new place in the layout. */
                anim->position = spec_value(script, "animate");
                lua_pop(L, 1);
                continue;
            }
            if (name && strcmp(name, "travel") == 0) {
                /* Not a property either: how travel's edges spring. */
                anim->travel = spec_value(script, "animate");
                lua_pop(L, 1);
                continue;
            }
            int prop = name ? prop_index(name) : -1;
            if (prop < 0)
                fail(script, "animate", "%s isn't something that animates: %s", name ? name : "a number",
                     "position, travel, width, height, opacity, translate_x, translate_y, scale, rotation, skew_x, skew_y, "
                     "tilt, reveal, radius, border, ring, background, color, border_color, ring_color, and an Arc's from and to");
            anim->spec[prop] = spec_value(script, "animate");
            lua_pop(L, 1);
        }
    } else if (type != LUA_TNIL) {
        fail(script, "animate", "expected spring { ... }, ease { ... }, true, or a table of them by property");
    }
    lua_pop(L, 1);
    moves_field(script, t, "enter", anim, true);
    moves_field(script, t, "exit", anim, false);
    node->anim = anim;
}

static void read_shadow(Script *script, int t, Node *node)
{
    lua_State *L = script->L;
    int type = field(script, t, "shadow");
    if (type == LUA_TTABLE) {
        int s = lua_gettop(L);
        node->shadow.x = number_field(script, s, "x", 0, -4096, 4096);
        node->shadow.y = number_field(script, s, "y", 2, -4096, 4096);
        node->shadow.blur = number_field(script, s, "blur", 8, 0, 512);
        node->shadow.spread = number_field(script, s, "spread", 0, -512, 512);
        node->shadow.color = (Color){0, 0, 0, 0.35f};
        color_field(script, s, "color", &node->shadow.color);
    } else if (type != LUA_TNIL) {
        fail(script, "shadow", "expected a table such as { blur = 8, y = 2 }, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
}

/* on_click and the rest are functions to call later, not bindings. */
static void read_events(Script *script, int t, Node *node)
{
    lua_State *L = script->L;
    static const struct {
        const char *name;
        unsigned bit;
    } handlers[] = {{"on_click", EVENT_CLICK},   {"on_scroll", EVENT_SCROLL}, {"on_hover", EVENT_HOVER},
                    {"on_press", EVENT_PRESS},   {"on_release", EVENT_PRESS}, {"on_key", EVENT_KEY},
                    {"on_change", EVENT_TEXT},  {"on_submit", EVENT_TEXT}, {"on_drag", EVENT_DRAG},
                    {"on_link", EVENT_LINK},     {"on_close", EVENT_CLOSE}, {"on_mods", EVENT_MODS},
                    {"on_motion", EVENT_MOTION}};
    for (size_t i = 0; i < sizeof handlers / sizeof *handlers; ++i) {
        int type = lua_getfield(L, t, handlers[i].name);
        if (type == LUA_TFUNCTION)
            node->events |= handlers[i].bit;
        else if (type != LUA_TNIL)
            fail(script, handlers[i].name, "expected a function, got %s", lua_typename(L, type));
        lua_pop(L, 1);
    }
    static const char *const cursor_names[] = {"default", "pointer", "text", "grab", "not-allowed", "col-resize"};
    static const int cursor_values[] = {CURSOR_DEFAULT, CURSOR_POINTER, CURSOR_TEXT, CURSOR_GRAB, CURSOR_NOT_ALLOWED, CURSOR_COL_RESIZE};
    /* Something clickable shows the hand unless it says otherwise. */
    node->cursor = choice_field(script, t, "cursor", cursor_names, cursor_values, 6,
                                node->events & (EVENT_CLICK | EVENT_PRESS) ? CURSOR_POINTER : CURSOR_INHERIT);
}

static bool is_hovered(const Script *script, uint64_t key)
{
    const BuildContext *context = script->context;
    if (!context)
        return false;
    for (size_t i = 0; i < context->hovered_count; ++i) {
        if (context->hovered[i] == key)
            return true;
    }
    return false;
}

/* hovered = { background = "#...", scale = 1.05 }: values while the pointer
   is over the widget; pressed = { ... } while a button is held on it. */
static void read_style(Script *script, int t, Node *node, const char *key, bool active)
{
    lua_State *L = script->L;
    int type = lua_getfield(L, t, key);
    if (type == LUA_TNIL) {
        lua_pop(L, 1);
        return;
    }
    if (type != LUA_TTABLE)
        fail(script, key, "expected a table such as { background = \"#313244\" }, got %s", lua_typename(L, type));
    node->styled = true;
    if (active) {
        int style = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, style)) {
            const char *name = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : NULL;
            int prop = name ? prop_index(name) : -1;
            if (prop < 0)
                fail(script, key, "%s can't change on hover: width, height, opacity, translate_x, translate_y, scale, "
                                  "rotation, skew_x, skew_y, tilt, reveal, radius, border, ring, background, color, "
                                  "border_color, ring_color, from, to",
                     name ? name : "a number");
            if (lua_type(L, -1) == LUA_TFUNCTION)
                lua_call(L, 0, 1);
            float value[4] = {0};
            prop_value(script, key, prop, value);
            node_prop_set(node, prop, value);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
}

/* hovered or pressed read without applying it: its plain values into
   values (count set), or false if a value is a binding. */
static bool style_scan(Script *script, int t, const char *key, StyleValue *values, int *count)
{
    lua_State *L = script->L;
    *count = 0;
    int type = lua_getfield(L, t, key);
    if (type == LUA_TNIL) {
        lua_pop(L, 1);
        return true;
    }
    if (type != LUA_TTABLE)
        fail(script, key, "expected a table such as { background = \"#313244\" }, got %s", lua_typename(L, type));
    bool plain = true;
    int style = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, style)) {
        const char *name = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : NULL;
        int prop = name ? prop_index(name) : -1;
        if (prop < 0)
            fail(script, key, "%s can't change on hover: width, height, opacity, translate_x, translate_y, scale, "
                              "rotation, skew_x, skew_y, tilt, reveal, radius, border, ring, background, color, "
                              "border_color, ring_color, from, to",
                 name ? name : "a number");
        if (lua_type(L, -1) == LUA_TFUNCTION) {
            plain = false;
        } else if (plain && *count < PROP_COUNT) {
            values[*count] = (StyleValue){.prop = prop};
            prop_value(script, key, prop, values[*count].value);
            ++*count;
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return plain;
}

/* hovered and pressed: kept as plain values with the widget's own, for the
   pointer to switch without a build, and the ones in force applied. With
   a binding in either, they're applied as the build finds the pointer and
   the surface builds again as it moves. */
static void read_styles(Script *script, int t, Node *node, bool hovered, bool pressed)
{
    StyleValue on_hover[PROP_COUNT], on_press[PROP_COUNT];
    int hover_count, press_count;
    bool plain = style_scan(script, t, "hovered", on_hover, &hover_count);
    plain = style_scan(script, t, "pressed", on_press, &press_count) && plain;
    if (!plain) {
        read_style(script, t, node, "hovered", hovered);
        read_style(script, t, node, "pressed", hovered && pressed);
        return;
    }
    if (!hover_count && !press_count)
        return;
    /* The widget's own value of each property either changes. */
    StyleValue base[2 * PROP_COUNT];
    int base_count = 0;
    for (int i = 0; i < hover_count + press_count; ++i) {
        int prop = i < hover_count ? on_hover[i].prop : on_press[i - hover_count].prop;
        bool seen = false;
        for (int j = 0; j < base_count && !seen; ++j)
            seen = base[j].prop == prop;
        if (!seen) {
            base[base_count] = (StyleValue){.prop = prop};
            node_prop_get(node, prop, base[base_count++].value);
        }
    }
    NodeStyle *style = tree_alloc(script->tree, sizeof *style);
    StyleValue *values = tree_alloc(script->tree, sizeof *values * (size_t)(base_count + hover_count + press_count));
    if (!style || !values)
        luaL_error(script->L, "out of memory");
    memcpy(values, base, sizeof *values * (size_t)base_count);
    memcpy(values + base_count, on_hover, sizeof *values * (size_t)hover_count);
    memcpy(values + base_count + hover_count, on_press, sizeof *values * (size_t)press_count);
    *style = (NodeStyle){values, values + base_count, values + base_count + hover_count,
                         base_count, hover_count, press_count};
    node->style = style;
    for (int i = 0; hovered && i < hover_count; ++i)
        node_prop_set(node, on_hover[i].prop, on_hover[i].value);
    for (int i = 0; hovered && pressed && i < press_count; ++i)
        node_prop_set(node, on_press[i].prop, on_press[i].value);
}

/* A Material role of the theme by name, such as "on_surface". */
static Color theme_color(const Theme *theme, const char *name)
{
    uint32_t rgb = 0xffffff;
    for (int i = 0; i < theme->count; ++i) {
        if (strcmp(theme->names[i], name) == 0) {
            rgb = theme->rgb[i];
            break;
        }
    }
    return (Color){(rgb >> 16 & 0xff) / 255.0f, (rgb >> 8 & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1};
}

static uint64_t hash_bytes(uint64_t hash, const void *data, size_t length);

static void read_common(Script *script, int t, Node *node)
{
    node->width = node->base_width = number_field(script, t, "width", -1, 0, 16384);
    node->height = node->base_height = number_field(script, t, "height", -1, 0, 16384);
    node->min_width = number_field(script, t, "min_width", 0, 0, 16384);
    node->min_height = number_field(script, t, "min_height", 0, 0, 16384);
    node->max_width = number_field(script, t, "max_width", -1, 0, 16384);
    node->max_height = number_field(script, t, "max_height", -1, 0, 16384);
    node->grow = number_field(script, t, "grow", node->grow, 0, 1000);
    sides_field(script, t, "padding", node->padding, 4096);
    node->gap = number_field(script, t, "gap", 0, 0, 4096);
    node->align = choice_field(script, t, "align", align_names, align_values, 4, (int)node->align);
    node->justify = choice_field(script, t, "justify", justify_names, justify_values, 4, (int)node->justify);
    node->self = choice_field(script, t, "self", align_names, align_values, 4, -1);
    color_field(script, t, "background", &node->background);

    lua_State *L = script->L;
    int type = field(script, t, "gradient");
    if (type == LUA_TTABLE) {
        int g = lua_gettop(L);
        if (lua_rawlen(L, g) != 2)
            fail(script, "gradient", "expected two colors, as { \"#from\", \"#to\", angle = 90 }");
        lua_rawgeti(L, g, 1);
        node->background = color_value(script, "gradient");
        lua_pop(L, 1);
        lua_rawgeti(L, g, 2);
        node->gradient = color_value(script, "gradient");
        lua_pop(L, 1);
        node->has_gradient = true;
        node->gradient_angle = number_field(script, g, "angle", 0, -3600, 3600);
    } else if (type != LUA_TNIL) {
        fail(script, "gradient", "expected a table, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);

    sides_field(script, t, "radius", node->radius, 4096);
    node->shape = 0;
    if (field(script, t, "shape") != LUA_TNIL)
        node->shape = (float)shape_value(script, "shape");
    lua_pop(L, 1);
    node->shape_from = node->shape, node->morph = 1;
    /* border_dash = 6 (dashes and gaps of 6) or { 6, 4 }. */
    node->border_dash[0] = node->border_dash[1] = 0;
    int dash = field(script, t, "border_dash");
    if (dash == LUA_TNUMBER) {
        node->border_dash[0] = node->border_dash[1] = (float)number_value(script, "border_dash", 0, 1024);
    } else if (dash == LUA_TTABLE) {
        for (int i = 0; i < 2; ++i) {
            lua_rawgeti(L, -1, i + 1);
            node->border_dash[i] = lua_isnumber(L, -1) ? (float)lua_tonumber(L, -1) : 0;
            lua_pop(L, 1);
        }
    } else if (dash != LUA_TNIL) {
        fail(script, "border_dash", "is a number, or { dash, gap }");
    }
    lua_pop(L, 1);
    node->border = number_field(script, t, "border", 0, 0, 1024);
    node->border_color = theme_color(script->theme, "outline_variant");
    color_field(script, t, "border_color", &node->border_color);
    node->ring_width = number_field(script, t, "ring", 0, 0, 64);
    node->ring_color = theme_color(script->theme, "primary");
    color_field(script, t, "ring_color", &node->ring_color);
    node->opacity = number_field(script, t, "opacity", 1, 0, 1);
    node->clip = bool_field(script, t, "clip", node->kind == NODE_SCROLL);
    node->translate_x = number_field(script, t, "translate_x", 0, -16384, 16384);
    node->translate_y = number_field(script, t, "translate_y", 0, -16384, 16384);
    node->scale = number_field(script, t, "scale", 1, 0, 100);
    /* Any number of turns (a spinner counting up as long as music plays): as
       far as a float keeps a tenth of a degree. */
    node->rotation = number_field(script, t, "rotation", 0, -1e7, 1e7);
    node->skew_x = number_field(script, t, "skew_x", 0, -80, 80);
    node->skew_y = number_field(script, t, "skew_y", 0, -80, 80);
    node->tilt = number_field(script, t, "tilt", 0, -90, 90);
    node->perspective = number_field(script, t, "perspective", 1000, 50, 100000);
    node->reveal = number_field(script, t, "reveal", 1, 0, 1);
    node->reveal_x = number_field(script, t, "reveal_x", 0.5, -10, 10);
    node->reveal_y = number_field(script, t, "reveal_y", 0.5, -10, 10);
    node->origin_x = number_field(script, t, "origin_x", 0.5, -10, 10);
    node->origin_y = number_field(script, t, "origin_y", 0.5, -10, 10);
    int travel = field(script, t, "travel");
    if (travel == LUA_TSTRING) {
        size_t length;
        const char *name = lua_tolstring(L, -1, &length);
        node->travel = hash_bytes(0x7a5e11e57a5e11e5ull, name, length) | 1; /* Never 0. */
    } else if (travel != LUA_TNIL) {
        fail(script, "travel", "expected a name, got %s", lua_typename(L, travel));
    }
    lua_pop(L, 1);
    read_shadow(script, t, node);
    read_anim(script, t, node);
    read_events(script, t, node);
}

/* The text a Text or Icon shows: t[1] or t.text (t.icon). */
static const char *content_field(Script *script, int t, const char *key)
{
    lua_State *L = script->L;
    lua_rawgeti(L, t, 1);
    bool positional = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (positional) {
        lua_rawgeti(L, t, 1);
        if (lua_type(L, -1) == LUA_TFUNCTION)
            lua_call(L, 0, 1);
        if (lua_type(L, -1) != LUA_TSTRING && lua_type(L, -1) != LUA_TNUMBER)
            fail(script, key, "expected a string, got %s", luaL_typename(L, -1));
        const char *text = tree_strdup(script->tree, lua_tostring(L, -1));
        lua_pop(L, 1);
        if (lua_rawlen(L, t) > 1)
            fail(script, NULL, "takes one string, not children");
        return text ? text : "";
    }
    return string_field(script, t, key, "");
}

/* FNV-1a, for keys. */
static uint64_t hash_bytes(uint64_t hash, const void *data, size_t length)
{
    const unsigned char *bytes = data;
    for (size_t i = 0; i < length; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

static Node *read_node(Script *script, int t, uint64_t parent_key, int index);

/* Append the widget on top (or each widget of a plain list) to children. */
static void append_child(Script *script, Node *node, Node ***children, int *capacity, Node *child)
{
    if (node->child_count == *capacity) {
        int grown = *capacity ? *capacity * 2 : 8;
        Node **bigger = tree_alloc(script->tree, sizeof *bigger * (size_t)grown);
        if (!bigger)
            fail(script, NULL, "out of memory");
        if (node->child_count)
            memcpy(bigger, *children, sizeof *bigger * (size_t)node->child_count);
        *children = bigger;
        *capacity = grown;
    }
    (*children)[node->child_count++] = child;
}

/* How many children a table lists: up to its last integer key, not its
   length, which a nil in the middle ({ icon or nil, label }) makes either
   where the nil is or past it, as the table happens to be laid out. */
static int child_count(lua_State *L, int t)
{
    t = lua_absindex(L, t);
    int count = (int)lua_rawlen(L, t);
    lua_pushnil(L);
    while (lua_next(L, t)) {
        lua_pop(L, 1);
        if (lua_type(L, -1) == LUA_TNUMBER && lua_isinteger(L, -1)) {
            lua_Integer k = lua_tointeger(L, -1);
            if (k > count && k <= 1 << 20)
                count = (int)k;
        }
    }
    return count;
}

static void add_child(Script *script, Node *node, Node ***children, int *capacity, uint64_t key, int *index)
{
    lua_State *L = script->L;
    int type = lua_type(L, -1);
    if (type == LUA_TNIL || (type == LUA_TBOOLEAN && !lua_toboolean(L, -1)))
        return; /* Allows `cond and Widget {}`. */
    if (type != LUA_TTABLE)
        fail(script, NULL, "child %d is a %s, not a widget", *index + 1, lua_typename(L, type));
    int child_table = lua_gettop(L);
    lua_getfield(L, child_table, "__widget");
    bool widget = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (!widget) {
        /* A list of widgets, as a function returns for a list of things. */
        int count = child_count(L, child_table);
        lua_pushnil(L);
        if (lua_next(L, child_table) && count == 0) {
            lua_pop(L, 2);
            fail(script, NULL, "a plain table where a widget belongs: write Row { ... }, Text { ... } and so on");
        }
        lua_settop(L, child_table);
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(L, child_table, i);
            add_child(script, node, children, capacity, key, index);
            lua_pop(L, 1);
        }
        return;
    }
    Node *child = read_node(script, child_table, key, (*index)++);
    if (child->type && (strcmp(child->type, "Layer") == 0 || strcmp(child->type, "Window") == 0))
        fail(script, NULL, "a %s can't be inside another widget", child->type);
    append_child(script, node, children, capacity, child);
}

/* Scopes */

static void scope_table_free(Script *script, struct scope_table *table)
{
    for (size_t i = 0; i < table->count; ++i) {
        free(table->items[i].own.cells);
        free(table->items[i].deep.cells);
        if (script->L) {
            luaL_unref(script->L, LUA_REGISTRYINDEX, table->items[i].result);
            luaL_unref(script->L, LUA_REGISTRYINDEX, table->items[i].function);
            luaL_unref(script->L, LUA_REGISTRYINDEX, table->items[i].item);
        }
    }
    free(table->items);
    tree_free(&table->arena);
    *table = (struct scope_table){0};
}

static const struct scope *scope_find(const struct scope_table *table, uint64_t key)
{
    for (size_t i = 0; table && i < table->count; ++i) {
        if (table->items[i].key == key)
            return &table->items[i];
    }
    return NULL;
}

/* A new scope in next, as an index: a pointer would move as next grows. */
static int scope_add(Script *script)
{
    struct scope_table *table = &script->next;
    if (table->count == table->capacity) {
        size_t capacity = table->capacity ? table->capacity * 2 : 16;
        struct scope *grown = realloc(table->items, capacity * sizeof *grown);
        if (!grown)
            fail(script, NULL, "out of memory");
        table->items = grown;
        table->capacity = capacity;
    }
    table->items[table->count] = (struct scope){.result = LUA_NOREF, .function = LUA_NOREF, .item = LUA_NOREF};
    return (int)table->count++;
}

static void reads_copy(Script *script, struct reads *to, const struct reads *from)
{
    to->watches |= from->watches;
    for (int i = 0; i < from->count; ++i)
        reads_cell(script, to, from->cells[i]);
}

/* Where the pointer is, for scopes whose look follows it through a build. */
static uint64_t hover_hash(const BuildContext *context)
{
    uint64_t hash = 14695981039346656037ull;
    if (context) {
        hash = hash_bytes(hash, context->hovered, sizeof *context->hovered * context->hovered_count);
        hash = hash_bytes(hash, &context->pressed, sizeof context->pressed);
    }
    return hash;
}

static bool any_styled(const Node *node)
{
    if (node->styled)
        return true;
    for (int i = 0; i < node->child_count; ++i) {
        if (any_styled(node->children[i]))
            return true;
    }
    return false;
}

/* Nothing in reads has changed since the scope was last known clean. */
static bool reads_clean(const Script *script, const struct reads *reads, uint64_t serial)
{
    for (unsigned bit = 0; bit < 32; ++bit) {
        if ((reads->watches >> bit & 1) && script->watch_serial[bit] > serial)
            return false;
    }
    for (int i = 0; i < reads->count; ++i) {
        uint32_t id = reads->cells[i];
        const struct cell *cell = id < script->id_count ? script->by_id[id] : NULL;
        if (cell && cell->changed > serial)
            return false;
    }
    return true;
}

/* What was read before still counts: a change to it builds again, and the
   running scopes read it too. */
static void reads_replay(Script *script, const struct reads *reads)
{
    for (int i = 0; i < reads->count; ++i) {
        uint32_t id = reads->cells[i];
        if (id < script->id_count && script->by_id[id])
            script->by_id[id]->read = true;
        for (int j = 0; j < script->open_count; ++j)
            reads_cell(script, &script->next.items[script->open[j]].deep, id);
    }
    script->watches |= reads->watches;
    for (int j = 0; j < script->open_count; ++j)
        script->next.items[script->open[j]].deep.watches |= reads->watches;
}

/* A widget copied from a scope: its hovered and pressed as the pointer is
   now, its handlers from the slot's last build, and it counts. */
static void reuse_node(Script *script, Node *node)
{
    if (++script->nodes > MAX_NODES)
        fail(script, NULL, "more than %d widgets", MAX_NODES);
    const NodeStyle *style = node->style;
    if (style) {
        bool over = is_hovered(script, node->key), pressed = over && script->context && script->context->pressed;
        for (int i = 0; i < style->base_count; ++i)
            node_prop_set(node, style->base[i].prop, style->base[i].value);
        for (int i = 0; over && i < style->hovered_count; ++i)
            node_prop_set(node, style->hovered[i].prop, style->hovered[i].value);
        for (int i = 0; pressed && i < style->pressed_count; ++i)
            node_prop_set(node, style->pressed[i].prop, style->pressed[i].value);
    }
    if (node->events && script->handlers && script->old_handlers) {
        lua_State *L = script->L;
        if (lua_rawgeti(L, script->old_handlers, (lua_Integer)node->key) == LUA_TTABLE)
            lua_rawseti(L, script->handlers, (lua_Integer)node->key);
        else
            lua_pop(L, 1);
    }
    for (int i = 0; i < node->child_count; ++i)
        reuse_node(script, node->children[i]);
}

/* A scope from the last build into next, as it was, known clean now. */
static int ref_again(lua_State *L, int ref)
{
    if (ref == LUA_NOREF)
        return LUA_NOREF;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

static void scope_carry(Script *script, const struct scope *old)
{
    int at = scope_add(script);
    struct scope *scope = &script->next.items[at];
    *scope = *old;
    scope->serial = script->serial;
    scope->own = scope->deep = (struct reads){0};
    scope->nodes = NULL;
    scope->node_count = 0;
    scope->result = scope->function = scope->item = LUA_NOREF;
    reads_copy(script, &script->next.items[at].own, &old->own);
    reads_copy(script, &script->next.items[at].deep, &old->deep);
    scope = &script->next.items[at];
    scope->result = ref_again(script->L, old->result);
    scope->function = ref_again(script->L, old->function);
    scope->item = ref_again(script->L, old->item);
    if (old->node_count) {
        scope->nodes = tree_alloc(&script->next.arena, sizeof *scope->nodes * (size_t)old->node_count);
        if (!scope->nodes)
            fail(script, NULL, "out of memory");
    }
    for (int i = 0; i < old->node_count; ++i) {
        Node *kept = tree_copy(&script->next.arena, old->nodes[i]);
        if (!kept)
            fail(script, NULL, "out of memory");
        scope->nodes[scope->node_count++] = kept;
    }
}

/* How a scope is called: a function child, or a row of a Scroll's items. */
struct scope_call {
    uint64_t key;        /* The scope's. */
    int place;           /* What its place must be for the last one to count: the parent's child count, or the row. */
    uint64_t parent_key; /* Its widgets' keys follow from it... */
    int *index;          /* ... and their count. */
    int nargs;           /* Arguments above the function on the stack. */
    int function, item;  /* A row's, as stack indexes: equal to the last ones, or it runs; 0 for a function child. */
};

static bool same_ref(lua_State *L, int ref, int index)
{
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    bool same = lua_rawequal(L, -1, index);
    lua_pop(L, 1);
    return same;
}

/* The function on the stack under its arguments, as a scope: copied, read
   again or called, as what it read says. Leaves one value for the
   caller's pop. */
static void scope_run(Script *script, Node *node, Node ***children, int *capacity, const struct scope_call *call)
{
    lua_State *L = script->L;
    int max_open = (int)(sizeof script->open / sizeof *script->open);
    if (!script->scoping || script->open_count == max_open) {
        lua_call(L, call->nargs, 1);
        add_child(script, node, children, capacity, call->parent_key, call->index);
        return;
    }
    /* A function child inside one that ran is new; a row is the same when its function and item are. */
    const struct scope *old = script->fresh && !call->function ? NULL : scope_find(script->last, call->key);
    if (old && (old->parent_key != node->key || old->index != call->place))
        old = NULL; /* Something before it made a different number of widgets: its keys would differ. */
    if (old && call->function &&
        !(same_ref(L, old->function, call->function) && same_ref(L, old->item, call->item)))
        old = NULL;
    if (old && reads_clean(script, &old->deep, old->serial) &&
        (!old->styled || old->hover == hover_hash(script->context))) {
        /* Nothing in it changed: what it made, copied. */
        for (int i = 0; i <= old->nested; ++i)
            scope_carry(script, old + i);
        for (int i = 0; i < old->node_count; ++i) {
            Node *live = tree_copy(script->tree, old->nodes[i]);
            if (!live)
                fail(script, NULL, "out of memory");
            reuse_node(script, live);
            append_child(script, node, children, capacity, live);
            ++*call->index;
        }
        reads_replay(script, &old->deep);
        lua_pop(L, 1 + call->nargs);
        lua_pushnil(L);
        return;
    }
    bool again = old && reads_clean(script, &old->own, old->serial);
    int at = scope_add(script);
    struct scope *scope = &script->next.items[at];
    scope->key = call->key;
    scope->parent_key = node->key;
    scope->index = call->place;
    scope->serial = script->serial;
    if (call->function) {
        lua_pushvalue(L, call->function);
        script->next.items[at].function = luaL_ref(L, LUA_REGISTRYINDEX);
        lua_pushvalue(L, call->item);
        script->next.items[at].item = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    if (again) {
        /* Only something inside changed: what it returned, read again. */
        reads_replay(script, &old->own);
        reads_copy(script, &script->next.items[at].own, &old->own);
        reads_copy(script, &script->next.items[at].deep, &old->own);
        lua_pop(L, 1 + call->nargs);
        lua_rawgeti(L, LUA_REGISTRYINDEX, old->result);
    }
    script->open[script->open_count++] = at;
    if (!again) {
        script->fresh++;
        lua_call(L, call->nargs, 1);
    }
    lua_pushvalue(L, -1);
    script->next.items[at].result = luaL_ref(L, LUA_REGISTRYINDEX);
    int start = node->child_count;
    add_child(script, node, children, capacity, call->parent_key, call->index);
    if (!again)
        script->fresh--;
    script->open_count--;
    scope = &script->next.items[at];
    scope->nested = (int)script->next.count - at - 1;
    int count = node->child_count - start;
    if (count) {
        scope->nodes = tree_alloc(&script->next.arena, sizeof *scope->nodes * (size_t)count);
        if (!scope->nodes)
            fail(script, NULL, "out of memory");
    }
    for (int i = 0; i < count; ++i) {
        Node *kept = tree_copy(&script->next.arena, (*children)[start + i]);
        if (!kept)
            fail(script, NULL, "out of memory");
        scope->nodes[scope->node_count++] = kept;
        scope->styled |= any_styled(kept);
    }
    if (scope->styled)
        scope->hover = hover_hash(script->context);
}

static void read_children(Script *script, int t, Node *node)
{
    lua_State *L = script->L;
    int count = child_count(L, t);
    Node **children = NULL;
    int capacity = 0, index = 0;
    for (int i = 1; i <= count; ++i) {
        if (lua_rawgeti(L, t, i) == LUA_TFUNCTION) {
            struct scope_call call = {
                .key = hash_bytes(node->key ^ 0x5c09e5c09e5c09e5ull, &i, sizeof i),
                .place = node->child_count,
                .parent_key = node->key,
                .index = &index,
            };
            scope_run(script, node, &children, &capacity, &call);
        } else
            add_child(script, node, &children, &capacity, node->key, &index);
        lua_pop(L, 1);
    }
    node->children = children;
}

/* Scroll { items = list, row = function(item, i) return Row { ... } end,
   key = function(item) return item.id end, row_height = 40 }: only the
   rows in view, and a screen's worth either side, are built; each is a
   scope, kept while its function, its item and what it read stay the
   same. Without key, an item's key is its place. */
static void read_rows(Script *script, int t, Node *node)
{
    lua_State *L = script->L;
    int base = lua_gettop(L);
    if (lua_rawlen(L, t) > 0)
        fail(script, "items", "a Scroll with items makes its rows with row, so it takes no children");
    int type = field(script, t, "items");
    if (type != LUA_TTABLE)
        fail(script, "items", "expected a list, got %s", lua_typename(L, type));
    int items = lua_gettop(L);
    node->row_height = number_field(script, t, "row_height", -1, 1, 4096);
    if (node->row_height < 0)
        fail(script, "row_height", "a Scroll with items needs row_height, each row's height");
    if (lua_getfield(L, t, "row") != LUA_TFUNCTION)
        fail(script, "row", "expected a function (item, i) that returns the row's widget");
    int row = lua_gettop(L);
    type = lua_getfield(L, t, "key");
    if (type != LUA_TFUNCTION && type != LUA_TNIL)
        fail(script, "key", "expected a function (item) that returns its key, got %s", lua_typename(L, type));
    int key = type == LUA_TFUNCTION ? lua_gettop(L) : 0;
    int count = (int)lua_rawlen(L, items);
    node->virtual_rows = count;
    node->start_row = (int)number_field(script, t, "start", 0, 0, (float)(count > 0 ? count : 1)) - 1;

    /* What's in view, from the last layout; before one, the top. */
    float pitch = node->row_height + node->gap;
    float top = 0, bottom = node->height > 0 ? node->height : 1080;
    /* The Scroll may be in the surface's popup: the popup has its scroll. */
    const BuildContext *context = script->context;
    if (!context || !((context->widgets && widgets_scroll_view(context->widgets, node->key, &top, &bottom)) ||
                      (context->popup_widgets &&
                       widgets_scroll_view(context->popup_widgets, node->key, &top, &bottom)))) {
        top = widgets_start_offset(node); /* Opening: at start. */
        bottom += top;
    }
    /* The binding it's in runs again when it's scrolled past these rows:
       nothing else it read changes. */
    if (script->building) {
        script->watches |= WATCH_ROWS;
        scope_watch(script, WATCH_ROWS);
    }
    float margin = bottom - top;
    int first = (int)floorf((top - margin) / pitch), last = (int)ceilf((bottom + margin) / pitch);
    if (first < 0)
        first = 0;
    if (last > count - 1)
        last = count - 1;
    if (script->context && script->context->layer_only)
        last = first - 1; /* Each surface builds its own. */

    Node **children = NULL;
    int capacity = 0;
    uint64_t *keys = last >= first ? tree_alloc(script->tree, sizeof *keys * (size_t)(last - first + 1)) : NULL;
    if (last >= first && !keys)
        fail(script, NULL, "out of memory");
    for (int i = first; i <= last; ++i) {
        lua_rawgeti(L, items, i + 1);
        int item = lua_gettop(L);
        uint64_t hash = node->key ^ 0x7e57ab1e7e57ab1eull;
        if (key) {
            lua_pushvalue(L, key);
            lua_pushvalue(L, item);
            lua_call(L, 1, 1);
            if (lua_type(L, -1) != LUA_TSTRING && lua_type(L, -1) != LUA_TNUMBER)
                fail(script, "key", "returned %s for item %d: a string or a number", luaL_typename(L, -1), i + 1);
            size_t length;
            const char *text = lua_tolstring(L, -1, &length);
            hash = hash_bytes(hash, text, length);
            for (int j = 0; j < i - first; ++j) {
                if (keys[j] == hash)
                    fail(script, "key", "two items have the key %s: each needs its own", text);
            }
            lua_pop(L, 1);
        } else {
            hash = hash_bytes(hash, &i, sizeof i);
        }
        keys[i - first] = hash;
        lua_pushvalue(L, row);
        lua_pushvalue(L, item);
        lua_pushinteger(L, i + 1);
        int index = 0, start = node->child_count;
        struct scope_call call = {
            .key = hash, .place = i, .parent_key = hash, .index = &index, .nargs = 2, .function = row, .item = item,
        };
        scope_run(script, node, &children, &capacity, &call);
        lua_pop(L, 1);
        node->children = children;
        if (node->child_count - start != 1)
            fail(script, "row", "made %d widgets for item %d: it returns one", node->child_count - start, i + 1);
        children[start]->row_index = i;
        lua_pop(L, 1);
    }
    node->children = children;
    lua_settop(L, base);
}

/* Input { value = q.value, placeholder = "Search", on_change = ..., focus = true } */
static void read_input(Script *script, int t, Node *node)
{
    const Theme *theme = script->theme;
    lua_rawgeti(script->L, t, 1);
    bool bare = !lua_isnil(script->L, -1);
    lua_pop(script->L, 1);
    if (bare)
        fail(script, NULL, "takes value = ..., not a bare string");
    node->text = string_field(script, t, "value", "");
    node->placeholder = string_field(script, t, "placeholder", "");
    node->font = string_field(script, t, "font", theme->font);
    node->size = number_field(script, t, "size", theme->font_size, 1, 512);
    node->color = theme_color(theme, "on_surface");
    color_field(script, t, "color", &node->color);
    node->placeholder_color = node->color;
    node->placeholder_color.a *= 0.5f;
    color_field(script, t, "placeholder_color", &node->placeholder_color);
    node->selection_color = theme_color(theme, "primary");
    node->selection_color.a *= 0.35f;
    color_field(script, t, "selection_color", &node->selection_color);
    node->cursor_color = theme_color(theme, "primary");
    color_field(script, t, "cursor_color", &node->cursor_color);
    node->autofocus = bool_field(script, t, "focus", false);
    node->secret = bool_field(script, t, "secret", false);
    node->select_from = node->select_to = -1;
    if (lua_getfield(script->L, t, "select") == LUA_TTABLE) {
        lua_rawgeti(script->L, -1, 1);
        lua_rawgeti(script->L, -2, 2);
        if (lua_isinteger(script->L, -2) && lua_isinteger(script->L, -1)) {
            node->select_from = (int)lua_tointeger(script->L, -2);
            node->select_to = (int)lua_tointeger(script->L, -1);
        } else {
            fail(script, "select", "expected { from, to }, characters from 0");
        }
        lua_pop(script->L, 2);
    } else if (!lua_isnil(script->L, -1)) {
        fail(script, "select", "expected { from, to }, characters from 0");
    }
    lua_pop(script->L, 1);
    node->events |= EVENT_TEXT; /* Clicking it gives it the keyboard. */
    if (node->cursor == CURSOR_INHERIT)
        node->cursor = CURSOR_TEXT;
}

/* A List's items slide to new places, fade in, and fade out when they go,
   unless they say otherwise. */
static void list_defaults(Script *script, Node *list)
{
    for (int i = 0; i < list->child_count; ++i) {
        Node *child = list->children[i];
        NodeAnim *anim = (NodeAnim *)child->anim;
        if (!anim) {
            anim = tree_alloc(script->tree, sizeof *anim);
            if (!anim)
                fail(script, NULL, "out of memory");
            child->anim = anim;
        }
        if (anim->position.kind == ANIM_NONE)
            anim->position = (AnimSpec){.kind = ANIM_SPRING, .stiffness = 380, .damping = 32};
        if (!anim->has_enter && !anim->has_exit) {
            anim->has_enter = anim->has_exit = 1u << PROP_OPACITY;
            anim->enter[PROP_OPACITY][0] = anim->exit[PROP_OPACITY][0] = 0;
            anim->has_enter |= 1u << PROP_TRANSLATE_Y;
            anim->enter[PROP_TRANSLATE_Y][0] = -6;
        }
    }
}

static Node *read_node(Script *script, int t, uint64_t parent_key, int index)
{
    lua_State *L = script->L;
    if (script->depth >= MAX_DEPTH)
        fail(script, NULL, "nested more than %d deep", MAX_DEPTH);
    if (++script->nodes > MAX_NODES)
        fail(script, NULL, "more than %d widgets", MAX_NODES);
    lua_getfield(L, t, "__widget");
    const char *name = lua_tostring(L, -1);
    if (!name) {
        lua_pop(L, 1);
        fail(script, NULL, "a plain table where a widget belongs: write Row { ... }, Text { ... } and so on");
    }
    name = tree_strdup(script->tree, name);
    lua_pop(L, 1);
    script->path[++script->depth] = name;

    enum node_kind kind = NODE_BOX;
    const char *const *keys = NULL;
    bool container = true;
    if (strcmp(name, "Row") == 0) {
        kind = NODE_ROW;
    } else if (strcmp(name, "Column") == 0) {
        kind = NODE_COLUMN;
    } else if (strcmp(name, "Spacer") == 0) {
        kind = NODE_SPACER, container = false;
    } else if (strcmp(name, "Text") == 0) {
        kind = NODE_TEXT, keys = text_keys, container = false;
    } else if (strcmp(name, "Icon") == 0) {
        kind = NODE_TEXT, keys = icon_keys, container = false;
    } else if (strcmp(name, "Image") == 0) {
        kind = NODE_IMAGE, keys = image_keys, container = false;
    } else if (strcmp(name, "Input") == 0) {
        kind = NODE_INPUT, keys = input_keys, container = false;
    } else if (strcmp(name, "Scroll") == 0) {
        kind = NODE_SCROLL, keys = scroll_keys;
    } else if (strcmp(name, "List") == 0) {
        kind = NODE_COLUMN;
    } else if (strcmp(name, "Popup") == 0) {
        kind = NODE_COLUMN, keys = popup_keys;
    } else if (strcmp(name, "Arc") == 0) {
        kind = NODE_ARC, keys = arc_keys, container = false;
    } else if (strcmp(name, "Wave") == 0) {
        kind = NODE_WAVE, keys = wave_keys, container = false;
    } else if (strcmp(name, "Layer") == 0) {
        keys = layer_keys;
    } else if (strcmp(name, "Window") == 0) {
        keys = window_keys;
    }
    Node *node = tree_alloc(script->tree, sizeof *node);
    if (!node)
        fail(script, NULL, "out of memory");
    node_defaults(node, kind);
    node->type = name;
    if (strcmp(name, "Layer") == 0 || strcmp(name, "Window") == 0)
        node->align = ALIGN_STRETCH;

    /* The key: the widget's id when it has one, else its place. Animation
       follows a widget across builds by it. */
    uint64_t key = hash_bytes(parent_key ? parent_key : 14695981039346656037ull, name, strlen(name));
    int type = field(script, t, "id");
    if (type == LUA_TSTRING || type == LUA_TNUMBER) {
        size_t length;
        const char *id = lua_tolstring(L, -1, &length);
        key = hash_bytes(key ^ 0x9e3779b97f4a7c15ull, id, length);
        node->id = tree_strdup(script->tree, id);
    } else if (type == LUA_TNIL) {
        key = hash_bytes(key, &index, sizeof index);
    } else {
        fail(script, "id", "expected a string or a number, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
    node->key = key;

    check_keys(script, t, keys);
    if (!container && kind != NODE_TEXT && kind != NODE_IMAGE && kind != NODE_INPUT && lua_rawlen(L, t) > 0)
        fail(script, NULL, "takes no children");
    read_common(script, t, node);

    const Theme *theme = script->theme;
    if (kind == NODE_TEXT) {
        bool icon = strcmp(name, "Icon") == 0;
        node->text = content_field(script, t, icon ? "icon" : "text");
        bool symbol_named = false;
        if (icon && node->text) {
            const char *symbol = icon_text(script, node->text);
            symbol_named = symbol && symbol != node->text;
            if (!symbol)
                fail(script, "icon", "no Material Symbol is named %s (fonts.google.com/icons has their names)",
                     node->text);
            node->text = symbol;
        }
        const char *font = string_field(script, t, "font", icon ? theme->icon_font : theme->font);
        bool bold = !icon && bool_field(script, t, "bold", false);
        bool italic = !icon && bool_field(script, t, "italic", false);
        /* The axes of a variable font: weight 100 to 1000 (bold is 700),
           stretch (wdth) a percentage, round 0 to 100; a font without the
           axis gets the nearest weight fontconfig has, and no stretch or
           round. All three animate. */
        node->weight = icon ? 0 : (float)number_field(script, t, "weight", bold ? 700 : 0, 0, 1000);
        node->stretch = icon ? 0 : (float)number_field(script, t, "stretch", 0, 0, 200);
        node->font_round = icon ? -1 : (float)number_field(script, t, "round", -1, -1, 100);
        node->fill = -1;
        if (icon) {
            /* Material Symbols' axes: FILL for the active state, wght to
               match the text beside it, opsz following the size. */
            node->weight = (float)number_field(script, t, "weight", 0, 0, 1000);
            node->fill = (float)number_field(script, t, "fill", 0, 0, 1);
        }
        /* Any axis by its tag: axes = { opsz = 36, GRAD = 50 }. */
        node->font_axes = NULL;
        lua_getfield(L, t, "axes");
        if (lua_istable(L, -1)) {
            char axes[256] = "";
            int n = 0;
            lua_pushnil(L);
            while (lua_next(L, -2)) {
                const char *tag = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : NULL;
                if (!tag || strlen(tag) != 4 || !lua_isnumber(L, -1))
                    fail(script, "axes", "takes four-letter tags and numbers, such as { opsz = 36 }");
                if (n < (int)sizeof axes - 16)
                    n += snprintf(axes + n, sizeof axes - (size_t)n, "%s%s=%g", n ? "," : "", tag,
                                  floor(lua_tonumber(L, -1) + 0.5));
                lua_pop(L, 1);
            }
            node->font_axes = n ? tree_strdup(script->tree, axes) : NULL;
        } else if (!lua_isnil(L, -1)) {
            fail(script, "axes", "is a table, such as { opsz = 36 }");
        }
        lua_pop(L, 1);
        if (italic) {
            char pattern[512];
            snprintf(pattern, sizeof pattern, "%s:italic", font);
            font = tree_strdup(script->tree, pattern);
        }
        node->size = number_field(script, t, "size", theme->font_size, 1, 512);
        if (icon) {
            char opsz[24];
            snprintf(opsz, sizeof opsz, "opsz=%g", fmin(48, fmax(20, round(node->size))));
            node->font_axes = tree_strdup(script->tree, opsz);
            /* Material draws a 20 px symbol in a 24 px em: size is the
               symbol's, as a Nerd Font glyph's was. */
            if (symbol_named)
                node->size *= 1.2f;
        }
        node->font_base = font;
        node_font(node);
        node->color = theme_color(theme, "on_surface");
        color_field(script, t, "color", &node->color);
        if (!icon) {
            node->markup = bool_field(script, t, "markup", false);
            node->wrap = bool_field(script, t, "wrap", false);
            node->max_lines = (int)number_field(script, t, "max_lines", 0, 0, 10000);
            /* marquee = true moves at 30 px a second, or give the speed. */
            bool flag = field(script, t, "marquee") == LUA_TBOOLEAN;
            if (flag)
                node->marquee = lua_toboolean(script->L, -1) ? 30 : 0;
            lua_pop(script->L, 1);
            if (!flag)
                node->marquee = number_field(script, t, "marquee", 0, 0, 1000);
            node->link_color = theme_color(theme, "primary");
            color_field(script, t, "link_color", &node->link_color);
        }
    } else if (kind == NODE_IMAGE) {
        const char *path = content_field(script, t, "path");
        char *expanded = desk_expand_home(path);
        node->image = expanded ? tree_strdup(script->tree, expanded) : path;
        free(expanded);
        static const char *const fit_names[] = {"contain", "cover", "fill", "center", "screen"};
        static const int fit_values[] = {FIT_CONTAIN, FIT_COVER, FIT_FILL, FIT_CENTER, FIT_SCREEN};
        node->fit = choice_field(script, t, "fit", fit_names, fit_values, 5, FIT_CONTAIN);
        lua_getfield(script->L, t, "previous");
        if (lua_type(script->L, -1) == LUA_TSTRING)
            node->previous = tree_strdup(script->tree, lua_tostring(script->L, -1));
        lua_pop(script->L, 1);
        lua_getfield(script->L, t, "map");
        if (lua_type(script->L, -1) == LUA_TSTRING)
            node->map = tree_strdup(script->tree, lua_tostring(script->L, -1));
        lua_pop(script->L, 1);
        node->progress = number_field(script, t, "progress", 1, 0, 1);
        /* As render.c's shader numbers them: the subject's, then the simple ones. */
        static const char *const transition_names[] = {"ink",    "dust",    "sketch", "pencil", "cutout", "fade",
                                                       "wipe",   "iris",    "blinds", "pixels", "shatter", "burn",
                                                       "swirl",  "zoom",    "glitch", "tiles",  "ripple",
                                                       "vortex", "globe",   "galaxy", "tornado", "bloom", "drift",
                                                       "hourglass", "gather", "shards", "lift", "watercolour",
                                                       "focus", "spotlight", "silhouette", "neon", "hologram",
                                                       "halftone", "glass", "shadow", "peel", "origami"};
        static const int transition_values[] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12,
                                                13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25,
                                                26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37};
        node->transition = choice_field(script, t, "transition", transition_names, transition_values, 38, 0);
    } else if (kind == NODE_INPUT) {
        read_input(script, t, node);
    } else if (kind == NODE_ARC) {
        node->arc_from = number_field(script, t, "from", 0, -100, 100);
        node->arc_to = number_field(script, t, "to", 1, -100, 100);
        node->thickness = number_field(script, t, "thickness", 4, 0, 4096);
        node->color = theme_color(theme, "primary");
        color_field(script, t, "color", &node->color);
        node->track = (Color){0};
        color_field(script, t, "track", &node->track);
        node->amplitude = number_field(script, t, "amplitude", 0, 0, 512);
        node->wavelength = number_field(script, t, "waves", 12, 1, 200);
        node->wave_speed = number_field(script, t, "speed", 0, -50, 50);
    } else if (kind == NODE_WAVE) {
        node->progress = number_field(script, t, "progress", 1, 0, 1);
        node->thickness = number_field(script, t, "thickness", 4, 0, 512);
        node->color = theme_color(theme, "primary");
        color_field(script, t, "color", &node->color);
        node->track = theme_color(theme, "secondary_container");
        color_field(script, t, "track", &node->track);
        node->amplitude = number_field(script, t, "amplitude", 3, 0, 512);
        node->wavelength = number_field(script, t, "wavelength", 32, 4, 4096);
        node->wave_speed = number_field(script, t, "speed", 0, -50, 50);
    } else if (container) {
        if (kind == NODE_SCROLL && lua_getfield(L, t, "items") != LUA_TNIL) {
            lua_pop(L, 1);
            read_rows(script, t, node);
        } else {
            if (kind == NODE_SCROLL)
                lua_pop(L, 1);
            read_children(script, t, node);
        }
        if (kind == NODE_SCROLL) {
            int type = field(script, t, "follow");
            if (node->virtual_rows && type == LUA_TNUMBER) /* A Scroll of items: a row's number. */
                node->follow_row = (int)lua_tointeger(L, -1) - 1;
            else if (type == LUA_TSTRING || type == LUA_TNUMBER)
                node->follow = tree_strdup(script->tree, lua_tostring(L, -1));
            else if (type != LUA_TNIL)
                fail(script, "follow", "expected the id of a widget inside, got %s", lua_typename(L, type));
            lua_pop(L, 1);
            node->scrollbar = theme_color(theme, "on_surface");
            node->scrollbar.a *= 0.28f;
            color_field(script, t, "scrollbar", &node->scrollbar);
            node->fade = number_field(script, t, "fade", 0, 0, 256);
        } else if (strcmp(name, "List") == 0) {
            list_defaults(script, node);
        }
    }
    read_styles(script, t, node, is_hovered(script, key), script->context->pressed);
    if (strcmp(name, "Popup") == 0) {
        static const char *const places[] = {"below", "above", "right", "left", "pointer"};
        static const int values[] = {POPUP_BELOW, POPUP_ABOVE, POPUP_RIGHT, POPUP_LEFT, POPUP_POINTER};
        node->popup = true;
        node->popup_place = choice_field(script, t, "place", places, values, 5, POPUP_BELOW);
        node->popup_offset = number_field(script, t, "offset", 6, -4096, 4096);
        static const char *const alongs[] = {"start", "center", "end"};
        static const int along_values[] = {0, 1, 2};
        node->popup_along = choice_field(script, t, "along", alongs, along_values, 3, 0);
        node->popup_passive = bool_field(script, t, "passive", false);
        node->popup_hover = bool_field(script, t, "hover", false);
        if (node->popup_hover)
            node->popup_passive = true;
    }
    if (node->events && script->handlers) {
        lua_pushvalue(L, t);
        lua_rawseti(L, script->handlers, (lua_Integer)key);
    }
    script->depth--;
    return node;
}

/* anchor = "top" (the whole edge), "top-left" (a corner), "center", or a
   table of edges such as { "top", "left" }. */
static uint32_t read_anchor(Script *script, int t)
{
    lua_State *L = script->L;
    enum {
        TOP = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP,
        BOTTOM = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
        LEFT = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
        RIGHT = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
    };
    static const struct {
        const char *name;
        uint32_t edges;
    } shorthands[] = {
        {"top", TOP | LEFT | RIGHT},       {"bottom", BOTTOM | LEFT | RIGHT}, {"left", LEFT | TOP | BOTTOM},
        {"right", RIGHT | TOP | BOTTOM},   {"top-left", TOP | LEFT},          {"top-right", TOP | RIGHT},
        {"bottom-left", BOTTOM | LEFT},    {"bottom-right", BOTTOM | RIGHT},  {"center", 0},
        {"fill", TOP | BOTTOM | LEFT | RIGHT},
    };
    static const struct {
        const char *name;
        uint32_t edge;
    } edges[] = {{"top", TOP}, {"bottom", BOTTOM}, {"left", LEFT}, {"right", RIGHT}};
    int type = field(script, t, "anchor");
    uint32_t anchor = TOP | LEFT | RIGHT;
    if (type == LUA_TSTRING) {
        const char *text = lua_tostring(L, -1);
        size_t i = 0;
        while (i < sizeof shorthands / sizeof *shorthands && strcmp(shorthands[i].name, text) != 0)
            ++i;
        if (i == sizeof shorthands / sizeof *shorthands)
            fail(script, "anchor",
                 "\"%s\" isn't top, bottom, left, right, a corner such as top-left, center or fill", text);
        anchor = shorthands[i].edges;
    } else if (type == LUA_TTABLE) {
        anchor = 0;
        int count = (int)lua_rawlen(L, -1);
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(L, -1, i);
            const char *text = lua_tostring(L, -1);
            size_t j = 0;
            while (text && j < 4 && strcmp(edges[j].name, text) != 0)
                ++j;
            if (!text || j == 4)
                fail(script, "anchor", "expected edges: top, bottom, left, right");
            anchor |= edges[j].edge;
            lua_pop(L, 1);
        }
    } else if (type != LUA_TNIL) {
        fail(script, "anchor", "expected a string or a table of edges, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
    return anchor;
}

static void read_layer(Script *script, int t, LayerConfig *layer)
{
    lua_State *L = script->L;
    static const char *const layer_names[] = {"background", "bottom", "top", "overlay"};
    static const int layer_values[] = {ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM,
                                       ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY};
    layer->layer = (uint32_t)choice_field(script, t, "layer", layer_names, layer_values, 4,
                                          ZWLR_LAYER_SHELL_V1_LAYER_TOP);
    layer->anchor = read_anchor(script, t);
    float margin[4] = {0};
    sides_field(script, t, "margin", margin, 4096);
    for (int i = 0; i < 4; ++i)
        layer->margin[i] = (int)lroundf(margin[i]);
    int type = field(script, t, "exclusive");
    if (type == LUA_TBOOLEAN) {
        layer->exclusive_auto = lua_toboolean(L, -1);
    } else if (type == LUA_TNUMBER) {
        layer->exclusive = (int)number_value(script, "exclusive", -1, 16384);
    } else if (type != LUA_TNIL) {
        fail(script, "exclusive", "expected true, false or a number, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
    layer->output = string_field(script, t, "output", "all");
    layer->name_space = string_field(script, t, "namespace", "callia");
    layer->visible = bool_field(script, t, "visible", true);
    type = field(script, t, "input");
    if (type == LUA_TNIL || type == LUA_TBOOLEAN)
        layer->input = type == LUA_TNIL || lua_toboolean(L, -1) ? INPUT_ALL : INPUT_NONE;
    else if (type == LUA_TSTRING && strcmp(lua_tostring(L, -1), "shape") == 0)
        layer->input = INPUT_SHAPE;
    else
        fail(script, "input", "expected true, false or \"shape\"");
    lua_pop(L, 1);
    /* "exclusive" takes the keyboard while shown (a launcher); "on_demand"
       when clicked (a panel with a text field). */
    static const char *const keyboard_names[] = {"none", "exclusive", "on_demand"};
    static const int keyboard_values[] = {ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE,
                                          ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE,
                                          ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND};
    layer->keyboard = choice_field(script, t, "keyboard", keyboard_names, keyboard_values, 3,
                                   ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    layer->cover = bool_field(script, t, "cover", false);
}

/* A Window's settings: { width, height } pairs. */
static void pair_field(Script *script, int t, const char *key, int out[2])
{
    lua_State *L = script->L;
    int type = field(script, t, key);
    out[0] = out[1] = 0;
    if (type == LUA_TTABLE) {
        for (int i = 0; i < 2; ++i) {
            lua_rawgeti(L, -1, i + 1);
            if (!lua_isnumber(L, -1))
                fail(script, key, "expected { width, height }");
            out[i] = (int)number_value(script, key, 0, 16384);
            lua_pop(L, 1);
        }
    } else if (type != LUA_TNIL) {
        fail(script, key, "expected { width, height }, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
}

static void read_window(Script *script, int t, LayerConfig *layer)
{
    *layer = (LayerConfig){.window = true, .input = INPUT_ALL, .output = "all", .name_space = "callia"};
    layer->title = string_field(script, t, "title", "callia");
    layer->app_id = string_field(script, t, "app_id", "callia");
    layer->visible = bool_field(script, t, "visible", true);
    pair_field(script, t, "size", layer->size);
    pair_field(script, t, "min_size", layer->min_size);
}

/* Running */

static int build_protected(lua_State *L)
{
    Script *script = script_of(L);
    script->handlers = script->old_handlers = 0;
    if (script->context && script->context->slot) {
        lua_newtable(L);
        script->handlers = lua_gettop(L);
        /* The last build's, for the widgets scopes copy. */
        lua_rawgetp(L, LUA_REGISTRYINDEX, &handlers_key);
        if (lua_rawgetp(L, -1, script->context->slot) == LUA_TTABLE)
            script->old_handlers = lua_gettop(L);
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, script->root);
    int t = lua_gettop(L);
    script->depth = -1;
    script->nodes = 0;
    script->tree->root = read_node(script, t, 0, 0);
    script->depth = 0;
    bool window = script->tree->root->type && strcmp(script->tree->root->type, "Window") == 0;
    script->path[0] = window ? "Window" : "Layer";
    if (window) {
        read_window(script, t, &script->tree->layer);
    } else if (callia_greeter && callia_greeter_mode == GREETER_TEST) {
        /* login-theme test: the login screen in a window of the session. */
        read_window(script, t, &script->tree->layer);
        script->tree->layer.title = "Login screen (test)";
        script->tree->layer.app_id = "login-test";
        script->tree->layer.size[0] = 1280;
        script->tree->layer.size[1] = 800;
    } else {
        read_layer(script, t, &script->tree->layer);
    }
    if (script->handlers) {
        /* It worked: these are the slot's handlers now. */
        lua_rawgetp(L, LUA_REGISTRYINDEX, &handlers_key);
        lua_pushvalue(L, script->handlers);
        lua_rawsetp(L, -2, script->context->slot);
    }
    return 0;
}

static int load_protected(lua_State *L)
{
    Script *script = script_of(L);
    open_environment(script);
    /* The shared look, `style`, before the component's own code. */
    static const char style_source[] = {
#include "style-lua.h"
    };
    if (luaL_loadbufferx(L, style_source, sizeof style_source, "=style.lua", "t") != LUA_OK)
        return lua_error(L);
    lua_call(L, 0, 0);
    lua_call(L, 0, 1);
    /* The shell's components are Layers; an app is a Window. */
    const char *want = callia_app ? "Window" : "Layer";
    if (lua_type(L, -1) != LUA_TTABLE)
        return luaL_error(L, "the file must return a %s { ... }, not %s", want, luaL_typename(L, -1));
    lua_getfield(L, -1, "__widget");
    if (!lua_isstring(L, -1) || strcmp(lua_tostring(L, -1), want) != 0)
        return luaL_error(L, "the file must return a %s { ... }, not a %s%s", want,
                          lua_isstring(L, -1) ? lua_tostring(L, -1) : "plain table",
                          callia_app ? "" : " (a Window is an app's: run it with callia app NAME)");
    lua_pop(L, 1);
    script->root = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

/* Put "name: " before a message Lua didn't place in the file. */
static void name_message(const Script *script, const char *message, int status, char *error, size_t error_size)
{
    if (status == LUA_ERRMEM)
        message = "out of memory: a component may use 64 MiB";
    if (!message)
        message = "an error that isn't a string";
    size_t name_length = strlen(script->name);
    if (strncmp(message, script->name, name_length) == 0 && message[name_length] == ':')
        snprintf(error, error_size, "%s", message);
    else
        snprintf(error, error_size, "%s: %s", script->name, message);
}

char *script_read(const char *path, size_t *length, char *error, size_t error_size)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        snprintf(error, error_size, "%s", strerror(errno));
        return NULL;
    }
    char *source = malloc(SOURCE_BYTES + 1);
    *length = source ? fread(source, 1, SOURCE_BYTES + 1, file) : 0;
    bool failed = ferror(file);
    fclose(file);
    if (!source || failed) {
        snprintf(error, error_size, "can't read it");
    } else if (*length > SOURCE_BYTES) {
        snprintf(error, error_size, "larger than %d MiB", SOURCE_BYTES >> 20);
    } else {
        source[*length] = 0;
        return source;
    }
    free(source);
    return NULL;
}

Script *script_open(const char *name, const char *source, size_t length, const Theme *theme, KeepStore *keep,
                    char *error, size_t error_size)
{
    Script *script = calloc(1, sizeof *script);
    if (!script || !(script->name = strdup(name))) {
        free(script);
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    script->theme = theme;
    script->keep = keep;
    script->root = LUA_NOREF;
    script->on_message = LUA_NOREF;
    script->scoping = !getenv("CALLIA_NO_SCOPES");
    script->L = lua_newstate(lua_allocate, script);
    if (!script->L) {
        snprintf(error, error_size, "out of memory");
        script_close(script);
        return NULL;
    }
    lua_State *L = script->L;
    *(Script **)lua_getextraspace(L) = script;
    lua_sethook(L, time_hook, LUA_MASKCOUNT, 10000);
    start_clock(script);
    /* Messages name the file as "bar.lua:3:", not by its whole path. */
    char chunk_name[256];
    snprintf(chunk_name, sizeof chunk_name, "=%s", name);
    lua_pushcfunction(L, load_protected);
    int status = luaL_loadbufferx(L, source, length, chunk_name, "t");
    if (status == LUA_OK)
        status = lua_pcall(L, 1, 0, 0);
    if (status != LUA_OK) {
        name_message(script, lua_tostring(L, -1), status, error, error_size);
        script_close(script);
        return NULL;
    }
    script->dirty = true;
    return script;
}

static struct scope_table *scope_table_of(Script *script, const void *slot)
{
    for (size_t i = 0; i < script->table_count; ++i) {
        if (script->tables[i].slot == slot)
            return &script->tables[i];
    }
    return NULL;
}

/* The build worked: its scopes are the slot's now. */
static void scope_commit(Script *script)
{
    struct scope_table *table = scope_table_of(script, script->next.slot);
    if (!table) {
        struct scope_table *grown = realloc(script->tables, (script->table_count + 1) * sizeof *grown);
        if (!grown) {
            scope_table_free(script, &script->next);
            return;
        }
        script->tables = grown;
        table = &script->tables[script->table_count++];
    } else {
        scope_table_free(script, table);
    }
    *table = script->next;
    script->next = (struct scope_table){0};
}

static bool build_once(Script *script, Tree *tree, const BuildContext *context, char *error, size_t error_size)
{
    lua_State *L = script->L;
    script->open_count = script->fresh = 0;
    script->last = NULL;
    if (script->scoping) {
        script->last = scope_table_of(script, context->slot);
        if (!tree_init(&script->next.arena)) {
            snprintf(error, error_size, "out of memory");
            return false;
        }
        script->next.slot = context->slot;
    }
    if (!tree_init(tree)) {
        snprintf(error, error_size, "out of memory");
        return false;
    }
    if (context->first) {
        for (size_t i = 0; i < script->cell_count; ++i)
            script->cells[i]->read = false;
        script->watches &= WATCH_THEME_TOP;
    }
    script->context = context;
    script->tree = tree;
    script->building = true;
    /* Only the component's own build catches it up: a surface built again
       for a hover or a press mustn't swallow what a handler just changed. */
    if (context->first)
        script->dirty = false;
    start_clock(script);
    lua_pushcfunction(L, build_protected);
    int status = lua_pcall(L, 0, 0, 0);
    script->building = false;
    script->tree = NULL;
    script->context = NULL;
    script->open_count = script->fresh = 0;
    script->last = NULL;
    if (status != LUA_OK) {
        name_message(script, lua_tostring(L, -1), status, error, error_size);
        lua_pop(L, 1);
        tree_free(tree);
        scope_table_free(script, &script->next);
        return false;
    }
    if (script->scoping)
        scope_commit(script);
    return true;
}

/* CALLIA_CHECK=1: each build is made again without scopes, and what differs
   is said, as a scope that should have run and didn't. */

static bool same_text(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

static bool same_style(const NodeStyle *a, const NodeStyle *b)
{
    if (!a || !b)
        return a == b;
    return a->base_count == b->base_count && a->hovered_count == b->hovered_count &&
           a->pressed_count == b->pressed_count &&
           memcmp(a->base, b->base, sizeof *a->base * (size_t)a->base_count) == 0 &&
           memcmp(a->hovered, b->hovered, sizeof *a->hovered * (size_t)a->hovered_count) == 0 &&
           memcmp(a->pressed, b->pressed, sizeof *a->pressed * (size_t)a->pressed_count) == 0;
}

/* The node's own values: its strings, children and layout left out. */
static void check_blank(Node *node)
{
    node->type = node->id = node->text = node->font = node->image = node->previous = node->map = NULL;
    node->placeholder = node->follow = NULL;
    node->children = NULL;
    node->anim = NULL;
    node->style = NULL;
    node->x = node->y = node->w = node->h = node->measured_w = node->measured_h = 0;
}

static void check_node(Script *script, const Node *a, const Node *b, int *reported)
{
    if (*reported >= 5)
        return;
    const char *what = NULL;
    if (a->kind != b->kind || a->key != b->key)
        what = "a different widget";
    else if (a->child_count != b->child_count)
        what = "its children";
    else if (!same_text(a->text, b->text) || !same_text(a->font, b->font) || !same_text(a->image, b->image) ||
             !same_text(a->previous, b->previous) || !same_text(a->map, b->map) ||
             !same_text(a->placeholder, b->placeholder) || !same_text(a->follow, b->follow) ||
             !same_text(a->id, b->id))
        what = "its text, font, image or id";
    else if ((a->anim == NULL) != (b->anim == NULL) || (a->anim && memcmp(a->anim, b->anim, sizeof *a->anim) != 0))
        what = "its animate, enter or exit";
    else if (!same_style(a->style, b->style))
        what = "its hovered or pressed";
    else {
        Node x, y;
        memcpy(&x, a, sizeof x);
        memcpy(&y, b, sizeof y);
        check_blank(&x);
        check_blank(&y);
        if (memcmp(&x, &y, sizeof x) != 0)
            what = "its properties";
    }
    for (size_t i = 0; what && i < script->checked_count; ++i) {
        if (script->checked[i] == a->key)
            return; /* Said already. */
    }
    if (what && script->checked_count < sizeof script->checked / sizeof *script->checked)
        script->checked[script->checked_count++] = a->key;
    if (what) {
        fprintf(stderr, "callia: CALLIA_CHECK: %s: a %s%s%s isn't as a full build makes it (%s): a binding read "
                        "something that isn't a state or a service\n",
                script->name, a->type ? a->type : "widget", a->id ? " with id " : "", a->id ? a->id : "", what);
        ++*reported;
        return;
    }
    for (int i = 0; i < a->child_count; ++i)
        check_node(script, a->children[i], b->children[i], reported);
}

static bool check_wanted(void)
{
    static int wanted = -1;
    if (wanted < 0) {
        const char *value = getenv("CALLIA_CHECK");
        wanted = value && *value && strcmp(value, "0") != 0;
    }
    return wanted;
}

bool script_build(Script *script, Tree *tree, const BuildContext *context, char *error, size_t error_size)
{
    if (!build_once(script, tree, context, error, error_size))
        return false;
    if (check_wanted() && tree->root) {
        Tree full;
        char ignored[256];
        script->scoping = false;
        if (build_once(script, &full, context, ignored, sizeof ignored)) {
            int reported = 0;
            check_node(script, tree->root, full.root, &reported);
            tree_free(&full);
        }
        script->scoping = true;
    }
    return true;
}

bool script_dirty(const Script *script)
{
    return script->dirty;
}

unsigned script_watches(const Script *script)
{
    return script->watches;
}

void script_touch(Script *script, unsigned what)
{
    for (unsigned bit = 0; bit < 32; ++bit) {
        if (what >> bit & 1)
            script->watch_serial[bit] = ++script->serial;
    }
    if (script->watches & what)
        script->dirty = true;
    for (size_t i = 0; i < script->effect_count; ++i) {
        if (script->effects[i].watches & what) {
            script->effects[i].pending = true;
            script->effects_pending = true;
        }
    }
}

bool script_effects_pending(const Script *script)
{
    return script->effects_pending;
}

void script_run_effects(Script *script)
{
    if (!script->effects_pending)
        return;
    script->effects_pending = false;
    lua_State *L = script->L;
    /* A callback may add effects: walk by index. */
    for (size_t i = 0; i < script->effect_count; ++i) {
        if (!script->effects[i].pending)
            continue;
        script->effects[i].pending = false;
        start_clock(script);
        lua_pushcfunction(L, run_source);
        lua_rawgeti(L, LUA_REGISTRYINDEX, script->effects[i].source);
        int status = lua_pcall(L, 1, 1, 0);
        script->tracking = false;
        if (status != LUA_OK) {
            char text[1024];
            name_message(script, lua_tostring(L, -1), status, text, sizeof text);
            runtime_error(script, text);
            lua_pop(L, 1);
            continue;
        }
        struct effect *effect = &script->effects[i];
        effect->watches = script->tracked;
        effect->states = script->tracked_state;
        lua_rawgeti(L, LUA_REGISTRYINDEX, effect->previous);
        lua_rawgeti(L, -1, 1);
        if (lua_rawequal(L, -1, -3)) {
            lua_pop(L, 3);
            continue;
        }
        /* callback(now, before), with now kept as the next before. */
        lua_pushvalue(L, -3);
        lua_rawseti(L, -3, 1);
        lua_remove(L, -2); /* The table. */
        int before = lua_gettop(L), now = before - 1;
        lua_rawgeti(L, LUA_REGISTRYINDEX, effect->callback);
        lua_pushvalue(L, now);
        lua_pushvalue(L, before);
        lua_remove(L, before);
        lua_remove(L, now);
        call_callback(script, 2);
    }
}

double script_deadline(const Script *script)
{
    double deadline = -1;
    for (size_t i = 0; i < script->timer_count; ++i) {
        const struct timer *timer = &script->timers[i];
        if (timer->function != LUA_NOREF && (deadline < 0 || timer->next < deadline))
            deadline = timer->next;
    }
    for (size_t i = 0; i < script->command_count; ++i) {
        const struct command *command = &script->commands[i];
        if (command->pid == 0 && !command->done && command->kind != COMMAND_ONCE &&
            (deadline < 0 || command->next < deadline))
            deadline = command->next;
    }
    return deadline;
}

size_t script_pollfds(Script *script, struct pollfd *fds, size_t max)
{
    /* exec.run's finished ones go first, so the descriptors line up with
       the commands in script_events. */
    size_t kept = 0;
    for (size_t i = 0; i < script->command_count; ++i) {
        struct command *command = &script->commands[i];
        if (command->done) {
            free(command->line);
            free(command->output);
        } else {
            script->commands[kept++] = *command;
        }
    }
    script->command_count = kept;
    size_t count = 0;
    for (size_t i = 0; i < script->command_count && count < max; ++i)
        fds[count++] = (struct pollfd){script->commands[i].fd, POLLIN, 0};
    for (size_t i = 0; i < script->file_count && count < max; ++i)
        fds[count++] = (struct pollfd){script->files[i].watch.fd, POLLIN, 0};
    return count;
}

void script_events(Script *script, const struct pollfd *fds, size_t count, double now)
{
    lua_State *L = script->L;
    size_t at = 0;
    for (size_t i = 0; i < script->command_count; ++i, ++at) {
        struct command *command = &script->commands[i];
        if (at < count && command->fd >= 0 && fds[at].fd == command->fd && fds[at].revents)
            command_read(script, command, now);
        else if (command->kind != COMMAND_ONCE && command->pid == 0 && now >= command->next &&
                 !command_start(command, now))
            command->next = now + 5;
    }
    for (size_t i = 0; i < script->file_count; ++i, ++at) {
        struct watched_file *file = &script->files[i];
        if (at < count && file->watch.fd >= 0 && fds[at].fd == file->watch.fd && fds[at].revents &&
            desk_watch_changed(&file->watch, fds[at].revents)) {
            file_reread(script, file);
            cell_set(script, file->cell);
        }
    }
    /* Timers last: a callback may add timers, so walk by index. */
    for (size_t i = 0; i < script->timer_count; ++i) {
        struct timer *timer = &script->timers[i];
        if (timer->function == LUA_NOREF || now < timer->next)
            continue;
        if (timer->interval > 0) {
            timer->next += timer->interval;
            if (timer->next <= now)
                timer->next = now + timer->interval; /* Fell behind, as across a suspend: don't catch up. */
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, timer->function);
        if (timer->interval <= 0)
            timer_stop(script, timer);
        call_callback(script, 0);
    }
}

/* Push the handler named name of the widget keyed key in slot's tree, or
   return false. */
static bool push_handler(Script *script, const void *slot, uint64_t key, const char *name)
{
    lua_State *L = script->L;
    lua_rawgetp(L, LUA_REGISTRYINDEX, &handlers_key);
    if (lua_rawgetp(L, -1, slot) != LUA_TTABLE || lua_rawgeti(L, -1, (lua_Integer)key) != LUA_TTABLE ||
        lua_getfield(L, -1, name) != LUA_TFUNCTION) {
        lua_settop(L, 0);
        return false;
    }
    lua_replace(L, 1);
    lua_settop(L, 1);
    return true;
}

void script_click(Script *script, const void *slot, uint64_t key, const char *handler, const char *button)
{
    if (!push_handler(script, slot, key, handler))
        return;
    lua_pushstring(script->L, button);
    call_callback(script, 1);
}

static void push_mods(lua_State *L, unsigned mods)
{
    lua_createtable(L, 0, 4);
    lua_pushboolean(L, mods & DESK_MOD_SHIFT);
    lua_setfield(L, -2, "shift");
    lua_pushboolean(L, mods & DESK_MOD_CTRL);
    lua_setfield(L, -2, "ctrl");
    lua_pushboolean(L, mods & DESK_MOD_ALT);
    lua_setfield(L, -2, "alt");
    lua_pushboolean(L, mods & DESK_MOD_LOGO);
    lua_setfield(L, -2, "super");
}

bool script_key(Script *script, const void *slot, uint64_t key, const char *name, unsigned mods, const char *text)
{
    if (!push_handler(script, slot, key, "on_key"))
        return false;
    lua_pushstring(script->L, name);
    push_mods(script->L, mods);
    lua_pushstring(script->L, text);
    return call_callback_result(script, 3);
}

void script_mods(Script *script, const void *slot, uint64_t key, unsigned mods)
{
    if (!push_handler(script, slot, key, "on_mods"))
        return;
    push_mods(script->L, mods);
    call_callback(script, 1);
}

bool script_text(Script *script, const void *slot, uint64_t key, const char *handler, const char *text)
{
    if (!push_handler(script, slot, key, handler))
        return false;
    lua_pushstring(script->L, text);
    call_callback(script, 1);
    return true;
}

int script_message(Script *script, int count, char **words)
{
    lua_State *L = script->L;
    if (script->on_message == LUA_NOREF)
        return 0;
    lua_settop(L, 0);
    lua_rawgeti(L, LUA_REGISTRYINDEX, script->on_message);
    for (int i = 0; i < count; ++i)
        lua_pushstring(L, words[i]);
    call_callback(script, count);
    return 1;
}

void script_scroll(Script *script, const void *slot, uint64_t key, int steps_y, int steps_x)
{
    if (!push_handler(script, slot, key, "on_scroll"))
        return;
    lua_pushinteger(script->L, steps_y);
    lua_pushinteger(script->L, steps_x);
    call_callback(script, 2);
}

void script_drag(Script *script, const void *slot, uint64_t key, double x, double y, const char *phase,
                 double surface_x, double surface_y)
{
    if (!push_handler(script, slot, key, "on_drag"))
        return;
    lua_pushnumber(script->L, x);
    lua_pushnumber(script->L, y);
    lua_pushstring(script->L, phase);
    lua_pushnumber(script->L, surface_x);
    lua_pushnumber(script->L, surface_y);
    call_callback(script, 5);
}

void script_hover(Script *script, const void *slot, uint64_t key, bool inside)
{
    if (!push_handler(script, slot, key, "on_hover"))
        return;
    lua_pushboolean(script->L, inside);
    call_callback(script, 1);
}

void script_motion(Script *script, const void *slot, uint64_t key, double x, double y)
{
    if (!push_handler(script, slot, key, "on_motion"))
        return;
    lua_pushnumber(script->L, x);
    lua_pushnumber(script->L, y);
    call_callback(script, 2);
}

void script_forget(Script *script, const void *slot)
{
    if (!script)
        return;
    struct scope_table *table = scope_table_of(script, slot);
    if (table) {
        scope_table_free(script, table);
        *table = script->tables[--script->table_count];
    }
    lua_State *L = script->L;
    lua_rawgetp(L, LUA_REGISTRYINDEX, &handlers_key);
    lua_pushnil(L);
    lua_rawsetp(L, -2, slot);
    lua_pop(L, 1);
}

const char *script_take_error(Script *script)
{
    free(script->taken);
    script->taken = script->error;
    script->error = NULL;
    return script->taken;
}

void script_close(Script *script)
{
    if (!script)
        return;
    for (size_t i = 0; i < script->command_count; ++i) {
        command_stop(&script->commands[i]);
        if (script->commands[i].kind == COMMAND_ONCE && script->commands[i].callback != LUA_NOREF)
            luaL_unref(script->L, LUA_REGISTRYINDEX, script->commands[i].callback);
        free(script->commands[i].line);
        free(script->commands[i].output);
    }
    for (size_t i = 0; i < script->file_count; ++i) {
        desk_watch_close(&script->files[i].watch);
        free(script->files[i].path);
    }
    /* The scopes hold references into the Lua state: before it goes. */
    for (size_t i = 0; i < script->table_count; ++i)
        scope_table_free(script, &script->tables[i]);
    free(script->tables);
    scope_table_free(script, &script->next);
    /* Cells are freed with the Lua state; they mustn't find the script. */
    for (size_t i = 0; i < script->cell_count; ++i)
        script->cells[i]->script = NULL;
    script->cell_count = 0;
    if (script->L)
        lua_close(script->L);
    free(script->commands);
    free(script->files);
    free(script->effects);
    free(script->timers);
    free(script->cells);
    free(script->by_id);
    free(script->error);
    free(script->taken);
    free(script->name);
    free(script->focus_request);
    free(script->show_request);
    free(script);
}
