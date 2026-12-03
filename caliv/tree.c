#define _GNU_SOURCE
#include "caliv.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include "desk.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

/* Limits for one component: what a runaway script can cost. */
#define LOAD_MILLISECONDS 50
#define LUA_MEMORY (64u << 20)
#define MAX_DEPTH 64
#define MAX_NODES 20000
#define SOURCE_BYTES (4 << 20)

/* Arena */

struct chunk {
    struct chunk *next;
    size_t used, size;
    max_align_t data[];
};

struct Arena {
    struct chunk *chunks;
};

static void *arena_alloc(Arena *arena, size_t size)
{
    size = (size + sizeof(max_align_t) - 1) / sizeof(max_align_t) * sizeof(max_align_t);
    struct chunk *chunk = arena->chunks;
    if (!chunk || chunk->size - chunk->used < size) {
        size_t capacity = size > 16384 ? size : 16384;
        chunk = malloc(sizeof *chunk + capacity);
        if (!chunk)
            return NULL;
        chunk->next = arena->chunks;
        chunk->used = 0;
        chunk->size = capacity;
        arena->chunks = chunk;
    }
    void *memory = (char *)chunk->data + chunk->used;
    chunk->used += size;
    memset(memory, 0, size);
    return memory;
}

static void arena_free(Arena *arena)
{
    if (!arena)
        return;
    for (struct chunk *chunk = arena->chunks, *next; chunk; chunk = next) {
        next = chunk->next;
        free(chunk);
    }
    free(arena);
}

bool tree_init(Tree *tree)
{
    *tree = (Tree){0};
    tree->arena = calloc(1, sizeof *tree->arena);
    return tree->arena != NULL;
}

void tree_free(Tree *tree)
{
    arena_free(tree->arena);
    *tree = (Tree){0};
}

const char *tree_strdup(Tree *tree, const char *text)
{
    size_t length = strlen(text);
    char *copy = arena_alloc(tree->arena, length + 1);
    if (copy)
        memcpy(copy, text, length + 1);
    return copy;
}

static void node_defaults(Node *node, enum node_kind kind)
{
    node->kind = kind;
    node->width = node->height = -1;
    node->max_width = node->max_height = -1;
    node->opacity = 1;
    node->self = -1;
    node->align = kind == NODE_ROW ? ALIGN_CENTER : kind == NODE_COLUMN ? ALIGN_STRETCH : ALIGN_CENTER;
    node->justify = ALIGN_START;
    node->grow = kind == NODE_SPACER ? 1 : 0;
    node->color = (Color){1, 1, 1, 1};
    node->size = 14;
    node->fit = FIT_CONTAIN;
}

Node *tree_node(Tree *tree, enum node_kind kind, int child_capacity)
{
    Node *node = arena_alloc(tree->arena, sizeof *node);
    if (!node)
        return NULL;
    node_defaults(node, kind);
    if (child_capacity > 0) {
        node->children = arena_alloc(tree->arena, sizeof *node->children * (size_t)child_capacity);
        if (!node->children)
            return NULL;
    }
    return node;
}

/* The caller made room with child_capacity. */
void tree_add(Node *parent, Node *child)
{
    parent->children[parent->child_count++] = child;
}

/* Colors */

static int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

bool color_parse(const char *text, Color *color)
{
    if (text[0] != '#')
        return false;
    size_t length = strlen(text + 1);
    unsigned value[8];
    if (length != 3 && length != 6 && length != 8)
        return false;
    for (size_t i = 0; i < length; ++i) {
        int digit = hex(text[1 + i]);
        if (digit < 0)
            return false;
        value[i] = (unsigned)digit;
    }
    if (length == 3) {
        *color = (Color){value[0] / 15.0f, value[1] / 15.0f, value[2] / 15.0f, 1};
        return true;
    }
    float channel[4] = {0, 0, 0, 1};
    for (size_t i = 0; i < length / 2; ++i)
        channel[i] = (float)(value[2 * i] * 16 + value[2 * i + 1]) / 255.0f;
    *color = (Color){channel[0], channel[1], channel[2], channel[3]};
    return true;
}

/* Running a component */

struct load {
    lua_State *L;
    Tree *tree;
    const Theme *theme;
    struct timespec deadline;
    size_t memory;
    int nodes;
    /* The widgets from the root to the one being read, for messages. */
    const char *path[MAX_DEPTH + 1];
    int depth;
};

static void *lua_allocate(void *data, void *pointer, size_t old_size, size_t new_size)
{
    struct load *load = data;
    if (!pointer)
        old_size = 0;
    if (new_size == 0) {
        free(pointer);
        load->memory -= old_size;
        return NULL;
    }
    if (new_size > old_size && load->memory + (new_size - old_size) > LUA_MEMORY)
        return NULL;
    void *grown = realloc(pointer, new_size);
    if (grown)
        load->memory = load->memory - old_size + new_size;
    return grown;
}

static struct load *load_of(lua_State *L)
{
    return *(struct load **)lua_getextraspace(L);
}

static void time_hook(lua_State *L, lua_Debug *debug)
{
    (void)debug;
    struct load *load = load_of(L);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (now.tv_sec > load->deadline.tv_sec ||
        (now.tv_sec == load->deadline.tv_sec && now.tv_nsec > load->deadline.tv_nsec))
        luaL_error(L, "took longer than %d ms, stopped", LOAD_MILLISECONDS);
}

static const char *const widget_names[] = {"Layer", "Box", "Stack", "Row", "Column", "Spacer", "Text", "Icon", "Image"};

/* Layer { ... }: mark the table with its widget name. Text "hi" and
   Icon "x" take a bare string. */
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

static int caliv_log(lua_State *L)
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
        fprintf(stderr, "caliv: %s:%d: %s\n", where.short_src, where.currentline, lua_tostring(L, -1));
    else
        fprintf(stderr, "caliv: %s\n", lua_tostring(L, -1));
    return 0;
}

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

/* caliv.alpha("#rrggbb", 0.5) -> "#rrggbb80" */
static int caliv_alpha(lua_State *L)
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

/* caliv.mix(a, b, t): t = 0 is a, 1 is b. */
static int caliv_mix(lua_State *L)
{
    Color a, b;
    if (!check_color(L, 1, &a))
        return luaL_argerror(L, 1, "expected a color");
    if (!check_color(L, 2, &b))
        return luaL_argerror(L, 2, "expected a color");
    float t = (float)luaL_checknumber(L, 3);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    Color c = {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
    push_color(L, c);
    return 1;
}

static void open_environment(struct load *load)
{
    lua_State *L = load->L;
    luaL_openlibs(L);
    for (size_t i = 0; i < sizeof widget_names / sizeof *widget_names; ++i) {
        lua_pushstring(L, widget_names[i]);
        lua_pushcclosure(L, widget_new, 1);
        lua_setglobal(L, widget_names[i]);
    }
    lua_newtable(L);
    lua_pushcfunction(L, caliv_log);
    lua_setfield(L, -2, "log");
    lua_pushcfunction(L, caliv_alpha);
    lua_setfield(L, -2, "alpha");
    lua_pushcfunction(L, caliv_mix);
    lua_setfield(L, -2, "mix");
    lua_pushliteral(L, CALIV_VERSION);
    lua_setfield(L, -2, "version");
    lua_setglobal(L, "caliv");
    lua_pushcfunction(L, caliv_log);
    lua_setglobal(L, "print");

    const Theme *theme = load->theme;
    lua_newtable(L);
    for (int i = 0; i < theme->count; ++i) {
        uint32_t rgb = theme->rgb[i];
        push_color(L, (Color){(rgb >> 16 & 0xff) / 255.0f, (rgb >> 8 & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1});
        lua_setfield(L, -2, theme->names[i]);
    }
    lua_pushstring(L, theme->font);
    lua_setfield(L, -2, "font");
    lua_pushnumber(L, theme->font_size);
    lua_setfield(L, -2, "font_size");
    lua_pushstring(L, theme->icon_font);
    lua_setfield(L, -2, "icon_font");
    lua_setglobal(L, "theme");
}

/* Reading the returned tables */

static int fail(struct load *load, const char *key, const char *format, ...)
{
    lua_State *L = load->L;
    luaL_Buffer buffer;
    luaL_buffinit(L, &buffer);
    for (int i = 0; i <= load->depth && i <= MAX_DEPTH; ++i) {
        if (i > 0)
            luaL_addstring(&buffer, " > ");
        luaL_addstring(&buffer, load->path[i]);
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
    return lua_error(L);
}

/* Push t[key]; a function is called and its result taken instead, so a
   property can be computed. */
static int field(struct load *load, int table, const char *key)
{
    lua_State *L = load->L;
    lua_getfield(L, table, key);
    if (lua_type(L, -1) == LUA_TFUNCTION) {
        lua_call(L, 0, 1);
    }
    return lua_type(L, -1);
}

static float number_field(struct load *load, int table, const char *key, float fallback, float low, float high)
{
    lua_State *L = load->L;
    int type = field(load, table, key);
    float value = fallback;
    if (type == LUA_TNUMBER) {
        value = (float)lua_tonumber(L, -1);
        if (!(value >= low && value <= high))
            fail(load, key, "%g is out of range (%g to %g)", value, low, high);
    } else if (type != LUA_TNIL) {
        fail(load, key, "expected a number, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
    return value;
}

static bool bool_field(struct load *load, int table, const char *key, bool fallback)
{
    lua_State *L = load->L;
    int type = field(load, table, key);
    bool value = fallback;
    if (type == LUA_TBOOLEAN)
        value = lua_toboolean(L, -1);
    else if (type != LUA_TNIL)
        fail(load, key, "expected true or false, got %s", lua_typename(L, type));
    lua_pop(L, 1);
    return value;
}

static const char *string_field(struct load *load, int table, const char *key, const char *fallback)
{
    lua_State *L = load->L;
    int type = field(load, table, key);
    const char *value = fallback;
    if (type == LUA_TSTRING || type == LUA_TNUMBER)
        value = tree_strdup(load->tree, lua_tostring(L, -1));
    else if (type != LUA_TNIL)
        fail(load, key, "expected a string, got %s", lua_typename(L, type));
    lua_pop(L, 1);
    if (value == NULL)
        fail(load, key, "out of memory");
    return value;
}

static Color color_value(struct load *load, const char *key)
{
    lua_State *L = load->L;
    Color color;
    if (!check_color(L, -1, &color)) {
        if (lua_type(L, -1) == LUA_TSTRING)
            fail(load, key, "\"%s\" isn't a color: use \"#rrggbb\" or \"#rrggbbaa\"", lua_tostring(L, -1));
        fail(load, key, "expected a color such as \"#1e1e2e\", got %s", luaL_typename(L, -1));
    }
    return color;
}

static bool color_field(struct load *load, int table, const char *key, Color *color)
{
    lua_State *L = load->L;
    if (field(load, table, key) == LUA_TNIL) {
        lua_pop(L, 1);
        return false;
    }
    *color = color_value(load, key);
    lua_pop(L, 1);
    return true;
}

/* A number, or a table of up to four, as in CSS: {all}, {vertical,
   horizontal}, {top, horizontal, bottom}, {top, right, bottom, left}. */
static void sides_field(struct load *load, int table, const char *key, float out[4], float high)
{
    lua_State *L = load->L;
    int type = field(load, table, key);
    if (type == LUA_TNUMBER) {
        float value = (float)lua_tonumber(L, -1);
        if (!(value >= 0 && value <= high))
            fail(load, key, "%g is out of range (0 to %g)", value, high);
        out[0] = out[1] = out[2] = out[3] = value;
    } else if (type == LUA_TTABLE) {
        int count = (int)lua_rawlen(L, -1);
        if (count < 1 || count > 4)
            fail(load, key, "expected 1 to 4 numbers, got %d", count);
        float v[4];
        for (int i = 0; i < count; ++i) {
            if (lua_rawgeti(L, -1, i + 1) != LUA_TNUMBER)
                fail(load, key, "expected numbers");
            v[i] = (float)lua_tonumber(L, -1);
            if (!(v[i] >= 0 && v[i] <= high))
                fail(load, key, "%g is out of range (0 to %g)", v[i], high);
            lua_pop(L, 1);
        }
        static const int pick[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
        for (int i = 0; i < 4; ++i)
            out[i] = v[pick[count - 1][i]];
    } else if (type != LUA_TNIL) {
        fail(load, key, "expected a number or a table of numbers, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
}

static int choice_field(struct load *load, int table, const char *key, const char *const *names, const int *values,
                        int count, int fallback)
{
    lua_State *L = load->L;
    int type = field(load, table, key);
    int value = fallback;
    if (type == LUA_TSTRING) {
        const char *text = lua_tostring(L, -1);
        int i = 0;
        while (i < count && strcmp(names[i], text) != 0)
            ++i;
        if (i == count) {
            char list[160] = "";
            for (int j = 0; j < count; ++j) {
                strncat(list, j ? ", " : "", sizeof list - strlen(list) - 1);
                strncat(list, names[j], sizeof list - strlen(list) - 1);
            }
            fail(load, key, "\"%s\" isn't one of %s", text, list);
        }
        value = values[i];
    } else if (type != LUA_TNIL) {
        fail(load, key, "expected a string, got %s", lua_typename(L, type));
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
    "width", "height", "min_width", "min_height", "max_width", "max_height", "grow", "padding", "gap", "align",
    "justify", "self", "background", "gradient", "radius", "border", "border_color", "opacity", "clip", NULL};
static const char *const text_keys[] = {"text", "font", "size", "color", "bold", "italic", NULL};
static const char *const icon_keys[] = {"icon", "font", "size", "color", NULL};
static const char *const image_keys[] = {"path", "fit", NULL};
static const char *const layer_keys[] = {"layer", "anchor", "margin", "exclusive", "output", "namespace", NULL};

static bool listed(const char *const *keys, const char *key)
{
    for (; keys && *keys; ++keys) {
        if (strcmp(*keys, key) == 0)
            return true;
    }
    return false;
}

static void check_keys(struct load *load, int table, const char *const *extra)
{
    lua_State *L = load->L;
    lua_pushnil(L);
    while (lua_next(L, table)) {
        lua_pop(L, 1);
        if (lua_type(L, -1) == LUA_TSTRING) {
            const char *key = lua_tostring(L, -1);
            if (strcmp(key, "__widget") != 0 && !listed(common_keys, key) && !listed(extra, key))
                fail(load, NULL, "unknown property \"%s\"", key);
        } else if (!lua_isinteger(L, -1)) {
            fail(load, NULL, "unexpected key of type %s", luaL_typename(L, -1));
        }
    }
}

static void read_common(struct load *load, int t, Node *node)
{
    node->width = number_field(load, t, "width", -1, 0, 16384);
    node->height = number_field(load, t, "height", -1, 0, 16384);
    node->min_width = number_field(load, t, "min_width", 0, 0, 16384);
    node->min_height = number_field(load, t, "min_height", 0, 0, 16384);
    node->max_width = number_field(load, t, "max_width", -1, 0, 16384);
    node->max_height = number_field(load, t, "max_height", -1, 0, 16384);
    node->grow = number_field(load, t, "grow", node->grow, 0, 1000);
    sides_field(load, t, "padding", node->padding, 4096);
    node->gap = number_field(load, t, "gap", 0, 0, 4096);
    node->align = choice_field(load, t, "align", align_names, align_values, 4, (int)node->align);
    node->justify = choice_field(load, t, "justify", justify_names, justify_values, 4, (int)node->justify);
    node->self = choice_field(load, t, "self", align_names, align_values, 4, -1);
    color_field(load, t, "background", &node->background);

    lua_State *L = load->L;
    int type = field(load, t, "gradient");
    if (type == LUA_TTABLE) {
        int g = lua_gettop(L);
        if (lua_rawlen(L, g) != 2)
            fail(load, "gradient", "expected two colors, as { \"#from\", \"#to\", angle = 90 }");
        lua_rawgeti(L, g, 1);
        node->background = color_value(load, "gradient");
        lua_pop(L, 1);
        lua_rawgeti(L, g, 2);
        node->gradient = color_value(load, "gradient");
        lua_pop(L, 1);
        node->has_gradient = true;
        node->gradient_angle = number_field(load, g, "angle", 0, -3600, 3600);
    } else if (type != LUA_TNIL) {
        fail(load, "gradient", "expected a table, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);

    sides_field(load, t, "radius", node->radius, 4096);
    node->border = number_field(load, t, "border", 0, 0, 1024);
    node->border_color = load->theme->count > DESK_BORDER_ACTIVE
                             ? (Color){(load->theme->rgb[DESK_BORDER_ACTIVE] >> 16 & 0xff) / 255.0f,
                                       (load->theme->rgb[DESK_BORDER_ACTIVE] >> 8 & 0xff) / 255.0f,
                                       (load->theme->rgb[DESK_BORDER_ACTIVE] & 0xff) / 255.0f, 1}
                             : (Color){1, 1, 1, 1};
    color_field(load, t, "border_color", &node->border_color);
    node->opacity = number_field(load, t, "opacity", 1, 0, 1);
    node->clip = bool_field(load, t, "clip", false);
}

static Color theme_color(const Theme *theme, int role)
{
    uint32_t rgb = role < theme->count ? theme->rgb[role] : 0xffffff;
    return (Color){(rgb >> 16 & 0xff) / 255.0f, (rgb >> 8 & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1};
}

/* The text a Text or Icon shows: t[1] or t.text (t.icon). */
static const char *content_field(struct load *load, int t, const char *key)
{
    lua_State *L = load->L;
    lua_rawgeti(L, t, 1);
    bool positional = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (positional) {
        lua_rawgeti(L, t, 1);
        if (lua_type(L, -1) == LUA_TFUNCTION)
            lua_call(L, 0, 1);
        if (lua_type(L, -1) != LUA_TSTRING && lua_type(L, -1) != LUA_TNUMBER)
            fail(load, key, "expected a string, got %s", luaL_typename(L, -1));
        const char *text = tree_strdup(load->tree, lua_tostring(L, -1));
        lua_pop(L, 1);
        if (lua_rawlen(L, t) > 1)
            fail(load, NULL, "takes one string, not children");
        return text ? text : "";
    }
    return string_field(load, t, key, "");
}

static Node *read_node(struct load *load, int t);

static void read_children(struct load *load, int t, Node *node)
{
    lua_State *L = load->L;
    int count = (int)lua_rawlen(L, t);
    if (count == 0)
        return;
    node->children = arena_alloc(load->tree->arena, sizeof *node->children * (size_t)count);
    if (!node->children)
        fail(load, NULL, "out of memory");
    for (int i = 1; i <= count; ++i) {
        int type = lua_rawgeti(L, t, i);
        if (type == LUA_TFUNCTION) {
            lua_call(L, 0, 1);
            type = lua_type(L, -1);
        }
        if (type == LUA_TNIL || (type == LUA_TBOOLEAN && !lua_toboolean(L, -1))) {
            lua_pop(L, 1); /* Allows `cond and Widget {}`. */
            continue;
        }
        if (type != LUA_TTABLE)
            fail(load, NULL, "child %d is a %s, not a widget", i, lua_typename(L, type));
        Node *child = read_node(load, lua_gettop(L));
        if (child->kind == NODE_BOX && child->type && strcmp(child->type, "Layer") == 0)
            fail(load, NULL, "a Layer can't be inside another widget");
        node->children[node->child_count++] = child;
        lua_pop(L, 1);
    }
}

static Node *read_node(struct load *load, int t)
{
    lua_State *L = load->L;
    if (load->depth >= MAX_DEPTH)
        fail(load, NULL, "nested more than %d deep", MAX_DEPTH);
    if (++load->nodes > MAX_NODES)
        fail(load, NULL, "more than %d widgets", MAX_NODES);
    lua_getfield(L, t, "__widget");
    const char *name = lua_tostring(L, -1);
    if (!name) {
        lua_pop(L, 1);
        fail(load, NULL, "a plain table where a widget belongs: write Row { ... }, Text { ... } and so on");
    }
    name = tree_strdup(load->tree, name);
    lua_pop(L, 1);
    load->path[++load->depth] = name;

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
    } else if (strcmp(name, "Layer") == 0) {
        keys = layer_keys;
    }
    Node *node = arena_alloc(load->tree->arena, sizeof *node);
    if (!node)
        fail(load, NULL, "out of memory");
    node_defaults(node, kind);
    node->type = name;
    if (strcmp(name, "Layer") == 0)
        node->align = ALIGN_STRETCH;

    check_keys(load, t, keys);
    if (!container && kind != NODE_TEXT && kind != NODE_IMAGE && lua_rawlen(L, t) > 0)
        fail(load, NULL, "takes no children");
    read_common(load, t, node);

    const Theme *theme = load->theme;
    if (kind == NODE_TEXT) {
        bool icon = strcmp(name, "Icon") == 0;
        node->text = content_field(load, t, icon ? "icon" : "text");
        const char *font = string_field(load, t, "font", icon ? theme->icon_font : theme->font);
        bool bold = !icon && bool_field(load, t, "bold", false);
        bool italic = !icon && bool_field(load, t, "italic", false);
        if (bold || italic) {
            char pattern[512];
            snprintf(pattern, sizeof pattern, "%s%s%s", font, bold ? ":bold" : "", italic ? ":italic" : "");
            font = tree_strdup(load->tree, pattern);
        }
        node->font = font;
        node->size = number_field(load, t, "size", theme->font_size, 1, 512);
        node->color = theme_color(theme, DESK_FOREGROUND);
        color_field(load, t, "color", &node->color);
    } else if (kind == NODE_IMAGE) {
        const char *path = content_field(load, t, "path");
        char *expanded = desk_expand_home(path);
        node->image = expanded ? tree_strdup(load->tree, expanded) : path;
        free(expanded);
        static const char *const fit_names[] = {"contain", "cover", "fill"};
        static const int fit_values[] = {FIT_CONTAIN, FIT_COVER, FIT_FILL};
        node->fit = choice_field(load, t, "fit", fit_names, fit_values, 3, FIT_CONTAIN);
    } else if (container) {
        read_children(load, t, node);
    }
    load->depth--;
    return node;
}

/* anchor = "top" (the whole edge), "top-left" (a corner), "center", or a
   table of edges such as { "top", "left" }. */
static uint32_t read_anchor(struct load *load, int t)
{
    lua_State *L = load->L;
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
    int type = field(load, t, "anchor");
    uint32_t anchor = TOP | LEFT | RIGHT;
    if (type == LUA_TSTRING) {
        const char *text = lua_tostring(L, -1);
        size_t i = 0;
        while (i < sizeof shorthands / sizeof *shorthands && strcmp(shorthands[i].name, text) != 0)
            ++i;
        if (i == sizeof shorthands / sizeof *shorthands)
            fail(load, "anchor", "\"%s\" isn't top, bottom, left, right, a corner such as top-left, center or fill",
                 text);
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
                fail(load, "anchor", "expected edges: top, bottom, left, right");
            anchor |= edges[j].edge;
            lua_pop(L, 1);
        }
    } else if (type != LUA_TNIL) {
        fail(load, "anchor", "expected a string or a table of edges, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
    return anchor;
}

static void read_layer(struct load *load, int t, LayerConfig *layer)
{
    lua_State *L = load->L;
    static const char *const layer_names[] = {"background", "bottom", "top", "overlay"};
    static const int layer_values[] = {ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM,
                                       ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY};
    layer->layer = (uint32_t)choice_field(load, t, "layer", layer_names, layer_values, 4,
                                          ZWLR_LAYER_SHELL_V1_LAYER_TOP);
    layer->anchor = read_anchor(load, t);
    float margin[4] = {0};
    sides_field(load, t, "margin", margin, 4096);
    for (int i = 0; i < 4; ++i)
        layer->margin[i] = (int)lroundf(margin[i]);
    int type = field(load, t, "exclusive");
    if (type == LUA_TBOOLEAN) {
        layer->exclusive_auto = lua_toboolean(L, -1);
    } else if (type == LUA_TNUMBER) {
        double zone = lua_tonumber(L, -1);
        if (!(zone >= -1 && zone <= 16384))
            fail(load, "exclusive", "%g is out of range (-1 to 16384)", zone);
        layer->exclusive = (int)zone;
    } else if (type != LUA_TNIL) {
        fail(load, "exclusive", "expected true, false or a number, got %s", lua_typename(L, type));
    }
    lua_pop(L, 1);
    layer->output = string_field(load, t, "output", "all");
    layer->name_space = string_field(load, t, "namespace", "caliv");
}

/* Runs in protected mode: the chunk is at 1, and errors become messages. */
static int load_protected(lua_State *L)
{
    struct load *load = load_of(L);
    open_environment(load);
    lua_call(L, 0, 1);
    if (lua_type(L, -1) != LUA_TTABLE)
        return luaL_error(L, "the file must return a Layer { ... }, not %s", luaL_typename(L, -1));
    int t = lua_gettop(L);
    load->path[0] = "Layer";
    load->depth = 0;
    lua_getfield(L, t, "__widget");
    if (!lua_isstring(L, -1) || strcmp(lua_tostring(L, -1), "Layer") != 0)
        return luaL_error(L, "the file must return a Layer { ... }, not a %s",
                          lua_isstring(L, -1) ? lua_tostring(L, -1) : "plain table");
    lua_pop(L, 1);
    load->depth = -1;
    load->tree->root = read_node(load, t);
    load->depth = 0;
    read_layer(load, t, &load->tree->layer);
    return 0;
}

char *tree_read(const char *path, size_t *length, char *error, size_t error_size)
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

bool tree_load(const char *name, const char *source, size_t length, const Theme *theme, Tree *tree, char *error,
               size_t error_size)
{
    struct load load = {.theme = theme};
    if (!tree_init(tree)) {
        snprintf(error, error_size, "out of memory");
        return false;
    }
    load.tree = tree;
    load.L = lua_newstate(lua_allocate, &load);
    if (!load.L) {
        snprintf(error, error_size, "out of memory");
        tree_free(tree);
        return false;
    }
    lua_State *L = load.L;
    *(struct load **)lua_getextraspace(L) = &load;
    clock_gettime(CLOCK_MONOTONIC, &load.deadline);
    load.deadline.tv_nsec += LOAD_MILLISECONDS * 1000000L;
    if (load.deadline.tv_nsec >= 1000000000L) {
        load.deadline.tv_sec++;
        load.deadline.tv_nsec -= 1000000000L;
    }
    lua_sethook(L, time_hook, LUA_MASKCOUNT, 10000);

    /* Messages name the file as "bar.lua:3:", not by its whole path. */
    char chunk_name[256];
    snprintf(chunk_name, sizeof chunk_name, "=%s", name);
    bool ok = false;
    lua_pushcfunction(L, load_protected);
    int status = luaL_loadbufferx(L, source, length, chunk_name, "t");
    if (status == LUA_OK) {
        status = lua_pcall(L, 1, 0, 0);
        ok = status == LUA_OK;
    }
    if (!ok) {
        const char *message = lua_tostring(L, -1);
        if (status == LUA_ERRMEM)
            message = "out of memory: a component may use 64 MiB";
        if (!message)
            message = "an error that isn't a string";
        size_t name_length = strlen(name);
        bool located = strncmp(message, name, name_length) == 0 && message[name_length] == ':';
        if (located)
            snprintf(error, error_size, "%s", message);
        else
            snprintf(error, error_size, "%s: %s", name, message);
        tree_free(tree);
    }
    lua_close(L);
    return ok;
}

/* Layout */

static float clampf(float value, float low, float high)
{
    if (high >= 0 && value > high)
        value = high;
    return value < low ? low : value;
}

static void measure(Node *node, double scale)
{
    float content_w = 0, content_h = 0;
    switch (node->kind) {
    case NODE_TEXT:
        render_text_size(node->font, node->size, scale, node->text, &content_w, &content_h);
        break;
    case NODE_IMAGE: {
        int w = 0, h = 0;
        if (render_image_size(node->image, &w, &h) && w > 0 && h > 0) {
            content_w = (float)w, content_h = (float)h;
            if (node->width >= 0 && node->height < 0)
                content_h = node->width * h / w;
            else if (node->height >= 0 && node->width < 0)
                content_w = node->height * w / h;
        }
        break;
    }
    case NODE_SPACER:
        break;
    default:
        for (int i = 0; i < node->child_count; ++i) {
            Node *child = node->children[i];
            measure(child, scale);
            if (node->kind == NODE_ROW) {
                content_w += child->measured_w + (i ? node->gap : 0);
                content_h = fmaxf(content_h, child->measured_h);
            } else if (node->kind == NODE_COLUMN) {
                content_h += child->measured_h + (i ? node->gap : 0);
                content_w = fmaxf(content_w, child->measured_w);
            } else {
                content_w = fmaxf(content_w, child->measured_w);
                content_h = fmaxf(content_h, child->measured_h);
            }
        }
    }
    float w = node->width >= 0 ? node->width : content_w + node->padding[1] + node->padding[3];
    float h = node->height >= 0 ? node->height : content_h + node->padding[0] + node->padding[2];
    node->measured_w = clampf(w, node->min_width, node->max_width);
    node->measured_h = clampf(h, node->min_height, node->max_height);
}

static void arrange(Node *node, float x, float y, float w, float h)
{
    node->x = x, node->y = y, node->w = w, node->h = h;
    if (node->child_count == 0)
        return;
    float left = x + node->padding[3], top = y + node->padding[0];
    float inner_w = fmaxf(0, w - node->padding[1] - node->padding[3]);
    float inner_h = fmaxf(0, h - node->padding[0] - node->padding[2]);

    if (node->kind != NODE_ROW && node->kind != NODE_COLUMN) {
        for (int i = 0; i < node->child_count; ++i) {
            Node *child = node->children[i];
            enum align align = child->self >= 0 ? (enum align)child->self : node->align;
            float cw = child->measured_w, ch = child->measured_h;
            if (align == ALIGN_STRETCH) {
                if (child->width < 0)
                    cw = clampf(inner_w, child->min_width, child->max_width);
                if (child->height < 0)
                    ch = clampf(inner_h, child->min_height, child->max_height);
            }
            float fx = align == ALIGN_CENTER ? 0.5f : align == ALIGN_END ? 1 : 0;
            arrange(child, left + (inner_w - cw) * fx, top + (inner_h - ch) * fx, cw, ch);
        }
        return;
    }

    bool row = node->kind == NODE_ROW;
    float main_size = row ? inner_w : inner_h, cross_size = row ? inner_h : inner_w;
    float used = node->gap * (float)(node->child_count - 1), total_grow = 0;
    for (int i = 0; i < node->child_count; ++i) {
        Node *child = node->children[i];
        used += row ? child->measured_w : child->measured_h;
        total_grow += child->grow;
    }
    float free_space = main_size - used;
    float position = row ? left : top, spacing = node->gap;
    if (free_space > 0 && total_grow <= 0) {
        if (node->justify == ALIGN_CENTER)
            position += free_space / 2;
        else if (node->justify == ALIGN_END)
            position += free_space;
        else if (node->justify == ALIGN_BETWEEN && node->child_count > 1)
            spacing += free_space / (float)(node->child_count - 1);
    }
    for (int i = 0; i < node->child_count; ++i) {
        Node *child = node->children[i];
        float main = row ? child->measured_w : child->measured_h;
        if (free_space > 0 && total_grow > 0)
            main += free_space * child->grow / total_grow;
        main = row ? clampf(main, child->min_width, child->max_width)
                   : clampf(main, child->min_height, child->max_height);
        enum align align = child->self >= 0 ? (enum align)child->self : node->align;
        float cross = row ? child->measured_h : child->measured_w;
        bool fixed = row ? child->height >= 0 : child->width >= 0;
        if (align == ALIGN_STRETCH && !fixed)
            cross = row ? clampf(cross_size, child->min_height, child->max_height)
                        : clampf(cross_size, child->min_width, child->max_width);
        float offset = align == ALIGN_CENTER ? (cross_size - cross) / 2 : align == ALIGN_END ? cross_size - cross : 0;
        if (row)
            arrange(child, position, top + offset, main, cross);
        else
            arrange(child, left + offset, position, cross, main);
        position += main + spacing;
    }
}

void tree_layout(Node *root, float width, float height, double scale)
{
    measure(root, scale);
    arrange(root, 0, 0, width > 0 ? width : root->measured_w, height > 0 ? height : root->measured_h);
}
