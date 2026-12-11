#ifndef CALLIA_H
#define CALLIA_H

/* callia, the desktop shell: one process that draws the panels on the edge of
   the screen, which are Lua components reloaded when they're saved.

   callia.c   the Wayland side, outputs, components, surfaces, the loop
   script.c  a component's Lua state: running it, building its tree from what
             it returns, bindings, timers, commands, watched files
   anim.c    animation: springs and eased tweens between builds
   tree.c    nodes, colors and layout
   render.c  EGL and GLES: shapes, shadows, text, images, transforms */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Running as an app (`callia app NAME`): one Window, none of the services
   only the shell may hold. */
extern bool callia_app;
extern char **callia_app_args; /* callia app NAME's arguments after its options: callia.args. */
extern int callia_app_arg_count;
/* Running as the login screen (`callia greeter`): one theme in a sandbox,
   the greeter table, and none of the shell's services. */
extern bool callia_greeter;
/* How the greeter runs: logging in through greetd; `--test`, in a window in
   the session with made-up users and a pretend login; `--check`, offscreen,
   once in each state, to report a theme's mistakes. */
enum { GREETER_LOGIN, GREETER_TEST, GREETER_CHECK };
#define LOGIN_API 2 /* The greeter table's version: a theme's metadata.conf names the one it needs. */
extern int callia_greeter_mode;
/* Where shared modules can be overridden: DIRECTORY/lib, NULL when unknown. */
extern const char *callia_lib_directory;
/* The components' directory, where callia.conf is: callia.directory in Lua. */
extern const char *callia_config_directory;

#define CALLIA_VERSION "0.7.0"

struct wl_display;
struct wl_surface;
struct pollfd;
struct lua_State;

/* Straight (not premultiplied) RGBA, each 0 to 1. */
typedef struct {
    float r, g, b, a;
} Color;

enum node_kind {
    NODE_BOX,    /* Children on top of each other. Layer and Stack too. */
    NODE_ROW,    /* Children left to right. */
    NODE_COLUMN, /* Children top to bottom. */
    NODE_SPACER, /* Empty; grows by default. */
    NODE_TEXT,   /* One line of text. Icon too, with the icon font. */
    NODE_IMAGE,
    NODE_INPUT,  /* One line of editable text. */
    NODE_SCROLL, /* Children top to bottom, scrolled within its height. */
    NODE_ARC,    /* A ring, or part of one, in the middle of its box. */
    NODE_WAVE,   /* A line across its box, wavy up to its progress, then a flat track. */
};

enum align {
    ALIGN_START,
    ALIGN_CENTER,
    ALIGN_END,
    ALIGN_STRETCH, /* Cross axis only. */
    ALIGN_BETWEEN, /* Main axis only: space between the children. */
};

enum fit {
    FIT_CONTAIN, /* The whole image, letterboxed. */
    FIT_COVER,   /* Filled, cut to the box. */
    FIT_FILL,    /* Stretched. */
    FIT_CENTER,  /* At its own size in the output's pixels, centered. */
    FIT_SCREEN,  /* Covering the whole output; the widget shows the part behind it. */
};

/* What can animate, and the names components use for them. */
enum prop {
    PROP_WIDTH,
    PROP_HEIGHT,
    PROP_OPACITY,
    PROP_TRANSLATE_X,
    PROP_TRANSLATE_Y,
    PROP_SCALE,
    PROP_ROTATION,
    PROP_RADIUS, /* Four corners. */
    PROP_BORDER,
    PROP_BACKGROUND,
    PROP_COLOR,
    PROP_BORDER_COLOR,
    PROP_SKEW_X,
    PROP_SKEW_Y,
    PROP_TILT,
    PROP_REVEAL,
    PROP_FROM, /* An Arc's ends, in turns. */
    PROP_TO,
    PROP_PROGRESS, /* An Image's transition from previous, 0 to 1. */
    PROP_WEIGHT,   /* A Text's font axes: wght, wdth, ROND. */
    PROP_STRETCH,
    PROP_ROUND,
    PROP_FILL,     /* An Icon's FILL, 0 outlined to 1 filled. */
    PROP_SHAPE,    /* The shape it's morphing from, to, and how far: (from, to, 0..1). */
    PROP_AMPLITUDE, /* A Wave's or an Arc's wave height, pixels. */
    PROP_RING,      /* The selection ring's width, standing off the edge. */
    PROP_RING_COLOR,
    PROP_COUNT,
};

/* Material 3's shapes, drawn by distance in the shader. kind: 0 the
   rectangle with its radius, 1 circle, 2 scalloped (bumps), 3 rayed,
   4 rounded polygon, 5 pill. */
typedef struct {
    const char *name;
    float kind, sides, amount, soft, turn;
} ShapeSpec;
extern const ShapeSpec shapes[];
extern const int shape_count;
int shape_index(const char *name); /* -1 for none by that name. */

extern const char *const prop_names[PROP_COUNT];

enum anim_kind { ANIM_NONE, ANIM_SPRING, ANIM_EASE };

typedef struct {
    enum anim_kind kind;
    float stiffness, damping; /* Spring. */
    float duration;           /* Ease, seconds. */
    float delay;              /* Seconds each move waits before it starts. */
    float bezier[4];          /* Ease: the curve's control points x1, y1, x2, y2. */
} AnimSpec;

/* A widget's animation settings: how each property moves, and the values
   it comes in from and leaves to. */
typedef struct {
    AnimSpec spec[PROP_COUNT];
    float enter[PROP_COUNT][4], exit[PROP_COUNT][4];
    uint32_t has_enter, has_exit; /* Bits by prop. */
    AnimSpec position; /* How it slides when its place changes; ANIM_NONE: it jumps. */
    AnimSpec travel;   /* How a travel widget's edges spring; ANIM_NONE: the default. */
} NodeAnim;

/* hovered = { ... } and pressed = { ... } as plain values: kept with the
   widget's own values for the same properties, so the pointer coming and
   going switches them without building again (anim_restyle). */
typedef struct {
    int prop;
    float value[4];
} StyleValue;

typedef struct {
    StyleValue *base, *hovered, *pressed;
    int base_count, hovered_count, pressed_count;
} NodeStyle;

typedef struct {
    float x, y, blur, spread;
    Color color;
} Shadow;

/* Pointer handlers a widget has. */
enum {
    EVENT_CLICK = 1 << 0, /* on_click(button) */
    EVENT_SCROLL = 1 << 1, /* on_scroll(steps_y, steps_x) */
    EVENT_HOVER = 1 << 2, /* on_hover(inside) */
    EVENT_PRESS = 1 << 3, /* on_press(button), on_release(button) */
    EVENT_KEY = 1 << 4,   /* on_key(key, mods, text) */
    EVENT_TEXT = 1 << 5,  /* An Input: on_change(text), on_submit(text) */
    EVENT_DRAG = 1 << 6,  /* on_drag(x, y, phase): fractions of the widget, "start", "move", "end" */
    EVENT_LINK = 1 << 7,  /* A Text's on_link(url): a link in its markup clicked */
    EVENT_CLOSE = 1 << 8, /* A Popup's on_close(why): a click outside it, or Escape */
    EVENT_MODS = 1 << 9,  /* A Layer's on_mods(mods): the modifiers held changed */
    EVENT_MOTION = 1 << 10, /* on_motion(x, y): the pointer moving over it, in px from its corner */
};

/* Where a Popup shows: on a side of the widget it's in (DESK_PLACE_* order), or at the pointer. */
enum { POPUP_BELOW, POPUP_ABOVE, POPUP_RIGHT, POPUP_LEFT, POPUP_POINTER };

enum cursor_shape { CURSOR_INHERIT, CURSOR_DEFAULT, CURSOR_POINTER, CURSOR_TEXT, CURSOR_GRAB, CURSOR_NOT_ALLOWED, CURSOR_COL_RESIZE };

typedef struct Node Node;

struct Node {
    enum node_kind kind;
    const char *type; /* As the component wrote it, for messages: "Row". */
    uint64_t key;     /* Identity across builds: from the path, or id. */
    const char *id;   /* As the component wrote it, or NULL. */
    Node **children;
    int child_count;

    /* Size in logical pixels; negative means from the content. */
    float width, height;
    float base_width, base_height; /* As built, before animation. */
    float min_width, min_height, max_width, max_height; /* max < 0: none. */
    float grow;              /* Share of the free space along the parent's main axis. */
    float padding[4];        /* Top, right, bottom, left. */
    float gap;               /* Between children of a row or column. */
    enum align align;        /* Children across the main axis (a box: both axes). */
    enum align justify;      /* Children along the main axis. */
    int self;                /* enum align for this node across its parent's axis; -1 follows the parent. */

    Color background;
    Color gradient;          /* Second color, when has_gradient. */
    bool has_gradient;
    float gradient_angle;    /* Degrees; 0 runs left to right, 90 top to bottom. */
    float radius[4];         /* Top-left, top-right, bottom-right, bottom-left. */
    float border;
    Color border_color;
    float ring_width;        /* ring: 2 pixels outside the edge, this wide; selection. */
    Color ring_color;
    float opacity;           /* Multiplies down the tree. */
    bool clip;               /* Cut children to this box (its rectangle). */
    Shadow shadow;           /* Drawn when its color has alpha. */

    /* Drawn moved, scaled, turned, slanted (degrees) and tilted away about
       the vertical axis (degrees, seen from perspective logical pixels
       away), about the center; layout ignores it. */
    float translate_x, translate_y, scale, rotation;
    float skew_x, skew_y, tilt, perspective;

    /* Drawn only inside a circle from (reveal_x, reveal_y), fractions of
       the box, whose radius goes from 0 at reveal = 0 to covering the box
       at 1: the widget and its children. */
    float reveal, reveal_x, reveal_y;
    /* What scale, rotation, skew and tilt turn about: fractions of the box (0.5, 0.5: the center). */
    float origin_x, origin_y;

    /* Arc: from and to in turns from the top, clockwise; the ring's
       thickness; the track is the whole ring under it, when it has alpha. */
    float arc_from, arc_to, thickness;
    /* Wave, and an Arc's wave: its height, the length of one wave (an Arc:
       how many around), and how many waves a second it travels. */
    float amplitude, wavelength, wave_speed;
    /* A Material shape (an index in shapes[]; 0 the rounded rectangle its
       radius makes), morphing from shape_from as morph goes 0 to 1. */
    float shape, shape_from, morph;
    float border_dash[2];   /* A dashed border: dash and gap lengths; 0 solid. */
    Color track;

    const NodeAnim *anim;    /* NULL when nothing animates. */

    unsigned events;         /* EVENT_* bits: the handlers it has. */
    int cursor;              /* enum cursor_shape; CURSOR_INHERIT follows the parent. */
    bool styled;             /* hovered or pressed has a binding: built again as the pointer comes and goes. */
    const NodeStyle *style;  /* hovered and pressed as plain values: switched without a build. */

    const char *text;        /* Text: UTF-8. */
    const char *font;        /* Fontconfig pattern, made by node_font from what's below. */
    const char *font_base;   /* The families, with :italic. */
    const char *font_axes;   /* Text's axes table, "opsz=36,GRAD=50", or NULL. */
    float weight;            /* 0: the font's own. */
    float stretch;           /* wdth, a percentage; 0: the font's own. */
    float font_round;        /* ROND, 0 to 100; -1: the font's own. */
    float fill;              /* An Icon's FILL, 0 to 1; -1: the font's own. */
    float size;              /* Pixels. */
    Color color;
    bool markup;             /* Text: <b>, <i>, <u>, <a href>, <br>, entities. */
    bool wrap;               /* Text: over lines at its width or max_width. */
    /* Layout's own: a wrapping Text narrowed to fit what its row leaves it
       (-1: not), and whether a widget holds such a Text, so it can shrink. */
    float fit_w;
    bool can_shrink;
    int max_lines;           /* Text: cut with "…" past this many; 0 none. */
    Color link_color;

    const char *image;       /* Image: a path, with ~ expanded. */
    enum fit fit;
    /* Image: the transition from previous, drawn by the map (edges, reveal
       times, the subject) while progress is below 1. */
    const char *previous, *map;
    float progress;
    int transition;          /* Image: 0 ink (needs the map), 1 dust, 2 shards, 3 static. */

    /* Input: text is what's typed, from the surface's field state. */
    const char *placeholder;
    Color placeholder_color, selection_color, cursor_color;
    size_t text_cursor, text_anchor; /* Byte offsets into text. */
    bool focused;
    bool ring;               /* Tab's focus is on it: a ring around it in the accent. */
    bool autofocus;          /* focus = true: takes the keyboard when built. */
    bool secret;         /* An Input showing a dot for each character: passwords. */
    int select_from, select_to; /* select = { from, to }: characters chosen when it's made, or -1. */
    float scroll_x;          /* How far the text is moved left to show the cursor. */

    /* Scroll */
    float scroll_y;          /* How far the content is scrolled. */
    float content_h;         /* The content's height, after layout. */
    float fade;              /* Its top and bottom edges fade over this many px where there's more past them. */
    const char *follow;      /* A descendant's id to keep in view. */
    int virtual_rows;        /* A Scroll of items: how many rows in all, of which only those near the view are built. */
    float row_height;        /* ... each this high, gap between. */
    int row_index;           /* A row of one: its place among them all. */
    int start_row;           /* A Scroll of items: the row it opens at (start), -1 for the top. */
    int follow_row;          /* A Scroll of items: the row to keep in view (follow), -1 for none. */
    bool popup;              /* A Popup: a column shown in a popup surface of its own, next to its parent. */
    int popup_place;         /* ... POPUP_* */
    float popup_offset;      /* ... this far from it. */
    int popup_along;         /* ... lined up with its start (0), center (1) or end (2) along that side. */
    bool popup_passive;      /* ... only shown: no keyboard, no grab, the pointer goes through (a tooltip). */
    bool popup_hover;        /* ... passive, but the pointer works on it: a card shown while hovered. */
    Color scrollbar;         /* Its thumb, drawn while the content overflows. */

    /* Lists */
    bool ghost;              /* Removed, playing its exit: drawn, but not laid out or hit. */
    bool ghost_done;         /* Its exit has played: not drawn either. */
    float ghost_x, ghost_y;  /* Where it was, from its parent's corner. */
    float shift_x, shift_y;  /* Drawn this far from its place as it slides to a new one. */
    /* travel = "name": one thing wherever the build puts it. Its edges spring
       from where the widget of that name was drawn last, in any parent. */
    uint64_t travel;         /* Hash of the name; 0: none. */

    /* Layout output, logical pixels relative to the surface. */
    float x, y, w, h;
    float measured_w, measured_h;
    float text_w;            /* A Text's own width on one line, from layout. */
    float marquee;           /* A Text wider than its box: px a second it moves along, 0 for none. */
};

/* Where a Layer takes the pointer: nowhere, everywhere, or only on the
   widgets with handlers (input = "shape"), so the rest lets clicks through. */
enum { INPUT_NONE, INPUT_ALL, INPUT_SHAPE };

/* Where a Layer goes: zwlr_layer_surface_v1's settings. */
typedef struct {
    uint32_t layer;     /* ZWLR_LAYER_SHELL_V1_LAYER_*. */
    uint32_t anchor;    /* ZWLR_LAYER_SURFACE_V1_ANCHOR_* bits. */
    int margin[4];      /* Top, right, bottom, left. */
    int exclusive;      /* Exclusive zone; -1 ignores others'. */
    bool exclusive_auto; /* Reserve the surface's own height (or width). */
    const char *output; /* An output's name, "all" or "focused". */
    const char *name_space;
    bool visible;
    int input; /* INPUT_*: where it takes the pointer; elsewhere clicks go through to what's below. */
    int keyboard; /* ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_*. */
    bool cover;   /* Follow whether windows cover it: screen.covered (livia-mode-v1 version 5). */
    /* A Window instead: an app's xdg toplevel. */
    bool window;
    const char *title, *app_id;
    int size[2], min_size[2]; /* Logical; 0 for the compositor's choice. */
} LayerConfig;

/* What a component produced: its nodes and its layer, in one arena. */
typedef struct Arena Arena;

typedef struct {
    Node *root;
    LayerConfig layer;
    Arena *arena;
} Tree;

/* The palette and fonts components see as `theme`. */
typedef struct {
    uint32_t rgb[64];
    const char *names[64];
    int count;
    bool dark;        /* The mode: theme.mode is "dark" or "light". */
    char light_at[8], dark_at[8]; /* "HH:MM": when auto turns light and dark today. */
    uint32_t seed;
    const char *font;  /* Monospace: theme.font. */
    const char *sans;  /* The interface's: theme.sans. */
    float font_size;
    const char *icon_font;
    /* callia.conf's [style], which the built-in `style` turns into the look. */
    bool glass;      /* Frosted glass where only the wallpaper is behind. */
    bool compositor_blur; /* [style] compositor_blur: the compositor blurs what's behind, windows too. */
    bool reduced_motion; /* [style] reduced_motion: no bounce, fades for shapes and panels. */
    float tint;      /* The glass's tint, 0 clear to 1 solid. */
    float blur;      /* How blurred the wallpaper behind the glass is, 0 to 1. */
    float opacity;   /* Solid surfaces' (panels, cards, the launcher). */
    float roundness; /* Corner rounding, 0 square to 2 twice as round. */
    uint32_t danger; /* Buttons that destroy something. */
} Theme;

/* tree.c */

bool tree_init(Tree *tree);
void tree_free(Tree *tree);

/* Memory from the tree's arena, zeroed, freed with the tree. */
void *tree_alloc(Tree *tree, size_t size);

/* Nodes with their defaults; strings copied into the tree. */
Node *tree_node(Tree *tree, enum node_kind kind, int child_capacity);
void node_defaults(Node *node, enum node_kind kind);
const char *tree_strdup(Tree *tree, const char *text);
void tree_add(Node *parent, Node *child);

/* A copy of source and everything under it, in tree's arena. NULL when
   memory runs out. */
Node *tree_copy(Tree *tree, const Node *source);

/* A property by enum prop, as four floats (one for most). get reads what
   the build gave; write sets the drawn value (animation); set sets both. */
void node_prop_get(const Node *node, int prop, float v[4]);
/* Builds node->font from font_base, the axes and font_axes, stepped so an
   animation uses a few dozen fonts, not one a frame. */
bool tree_waving(const Node *node);
void node_font(Node *node);
void node_prop_write(Node *node, int prop, const float v[4]);
void node_prop_set(Node *node, int prop, const float v[4]);

/* The nodes under (x, y), in logical pixels, from the root down to the
   deepest, after layout; return how many (at most max). Transforms are
   undone; clipped children are only hit inside their parent. */
int tree_hit(Node *root, float x, float y, Node **path, int max);
/* The node keyed key, and (x, y) in its own frame (through every
   transform above it); NULL when it isn't in the tree. */
Node *tree_local(Node *root, uint64_t key, float *x, float *y);
/* The node's own transform at a scale (1: logical pixels), as a 3×3
   matrix by rows, mapping its laid-out box to where it's drawn within its
   parent's frame; false when it's the identity. */
bool node_matrix(const Node *node, double scale, float m[9]);

/* Put back the sizes the build gave, which animation overwrites. */
void tree_restore_sizes(Node *root);

/* Every node's size from its content and settings, in measured_w and
   measured_h, for drawing at scale. */
void tree_measure(Node *root, double scale);

/* Measure and place every node for a surface of width × height logical
   pixels drawn at scale. A size of 0 lays out at the content's size; the
   root's size is then in root->w and root->h. */
void tree_layout(Node *root, float width, float height, double scale);

/* Parse "#rgb", "#rrggbb" or "#rrggbbaa". */
bool color_parse(const char *text, Color *color);

/* widgets.c: a surface's state for its widgets across builds. */
typedef struct Widgets Widgets;
typedef struct AnimStore AnimStore;
/* WIDGETS_ROWS: a Scroll of items scrolled past the rows built. */
enum { WIDGETS_MOVING = 1, WIDGETS_RELAYOUT = 2, WIDGETS_ROWS = 4 };
Widgets *widgets_new(void);
void widgets_free(Widgets *widgets);
/* A new build: its Inputs get their text and the focus, and widgets of old
   it dropped that have an exit to play go into it as ghosts. */
void widgets_built(Widgets *widgets, Tree *tree, const Tree *old);
/* Every frame before layout: scrolls step, ghosts whose exit played are
   hidden. Whether something still moves. */
bool widgets_before_layout(Widgets *widgets, Node *root, const AnimStore *anims, double now);
/* After layout: scrolls kept in range and following, Inputs scrolled to
   their cursor, widgets that changed places slide. WIDGETS_* bits. */
int widgets_after_layout(Widgets *widgets, Node *root, double now, double scale);
/* After a second layout: travel widgets drawn where their springs are again, without stepping them. */
void widgets_travel_again(Widgets *widgets, Node *root);
/* The focused widget's key (an Input, or a widget with on_click Tab
   went to), or 0. */
uint64_t widgets_focus(const Widgets *widgets);
/* Tab: the focus to the next widget that takes it (by 1) or the one
   before (-1), round from the end; its key, or 0 for none. */
uint64_t widgets_focus_move(Widgets *widgets, Tree *tree, int by);
void widgets_focus_clear(Widgets *widgets, Tree *tree);
/* The focus to the widget with this id that takes it; whether there was one. */
bool widgets_focus_id(Widgets *widgets, Tree *tree, const char *id);
/* Where a Scroll of items with start opens, in pixels from the top. */
float widgets_start_offset(const Node *node);
/* The Scrolls around key's widget scroll to show it; whether one moved. */
bool widgets_show(Widgets *widgets, Tree *tree, uint64_t key);
int widgets_show_id(Widgets *widgets, Tree *tree, const char *id);
/* A key for the focused Input: DESK_TEXT_*, and its text after. */
int widgets_key(Widgets *widgets, Tree *tree, uint32_t sym, unsigned mods, const char *utf8, const char **text);
/* A click on an Input at x: it takes the keyboard, the cursor goes there. */
void widgets_click(Widgets *widgets, Tree *tree, Node *input, float x, double scale);
/* Scroll a Scroll by pixels (down positive); the fingers lifting flings it. */
void widgets_scroll(Widgets *widgets, const Node *node, float pixels, double now);
void widgets_scroll_stop(Widgets *widgets, const Node *node, double now);
/* The span of the Scroll keyed key's content that shows now or is on its
   way to: from top to bottom, in pixels. False before its first layout. */
bool widgets_scroll_view(const Widgets *widgets, uint64_t key, float *top, float *bottom);

/* script.c */

typedef struct Script Script;

/* What callia.keep holds for a component, across reloads. */
typedef struct KeepStore KeepStore;
KeepStore *keep_new(void);
void keep_free(KeepStore *keep);

/* Read a component's source (at most 4 MiB, NUL-terminated). Return it (free
   it), or NULL with a message in error. */
char *script_read(const char *path, size_t *length, char *error, size_t error_size);

/* Run a component's source. name ("bar.lua") is how messages call it; the
   theme is read live, so it must outlive the script. Return NULL with a
   message in error, naming the file and the line where Lua gives one. */
Script *script_open(const char *name, const char *source, size_t length, const Theme *theme, KeepStore *keep,
                    char *error, size_t error_size);
void script_close(Script *script);

/* What a build is for. */
typedef struct {
    const char *screen;      /* The output's name; NULL for the focused output. */
    int screen_width, screen_height; /* What callia's bars leave of it; 0 when not known yet. */
    int screen_x, screen_y;          /* Where that starts on the output. */
    int output_width, output_height; /* The whole output, logical. */
    const void *slot;        /* Whose events the tree's handlers answer; NULL: none (a probe). */
    const uint64_t *hovered; /* Keys of the widgets under the pointer. */
    size_t hovered_count;
    bool pressed;            /* A button is held on hovered. */
    bool first;              /* The first build of a change: what bindings read starts over. */
    const Widgets *widgets;  /* The surface's: where its Scrolls are, for rows of items. */
    const Widgets *popup_widgets; /* Its popup's, for a Scroll in the popup. */
    bool layer_only;         /* Only the Layer's settings are wanted: Scrolls of items build no rows. */
    int covered;             /* A Layer with cover: 1 when a window is over it, 0 not, -1 not known. */
} BuildContext;

/* Build the tree from what the component returned, running its bindings.
   Return false with a message when a binding fails. */
bool script_build(Script *script, Tree *tree, const BuildContext *context, char *error, size_t error_size);

/* Run a widget's handler from the tree built for slot: on_click and
   on_press/on_release with a button name, on_scroll with steps down and
   right, on_hover with whether the pointer is inside. Errors go to
   script_take_error. */
void script_click(Script *script, const void *slot, uint64_t key, const char *handler, const char *button);
void script_scroll(Script *script, const void *slot, uint64_t key, int steps_y, int steps_x);
void script_hover(Script *script, const void *slot, uint64_t key, bool inside);
void script_motion(Script *script, const void *slot, uint64_t key, double x, double y);
/* on_drag(x, y, phase, surface_x, surface_y): x and y fractions of the widget,
   0 to 1; then where the pointer is on the surface, unclamped. */
void script_drag(Script *script, const void *slot, uint64_t key, double x, double y, const char *phase,
                 double surface_x, double surface_y);
/* on_key(name, mods, text) of the widget keyed key: whether it took the key. */
bool script_key(Script *script, const void *slot, uint64_t key, const char *name, unsigned mods, const char *text);
void script_mods(Script *script, const void *slot, uint64_t key, unsigned mods);
/* An Input's on_change or on_submit (handler) with its text; false if it has none. */
bool script_text(Script *script, const void *slot, uint64_t key, const char *handler, const char *text);
/* callia.on_message's function with the words of `callia msg`; 0 when it has none. */
int script_message(Script *script, int count, char **words);

/* The trees built for slot are gone: drop their handlers. */
void script_forget(Script *script, const void *slot);

/* Something a binding read has changed since the last build. */
bool script_dirty(const Script *script);
/* What callia.focus asked for, the caller's to free; NULL when nothing. */
char *script_take_focus(Script *script);
char *script_take_show(Script *script);

enum {
    WATCH_SECOND = 1 << 0,   /* A binding read the clock to the second. */
    WATCH_MINUTE = 1 << 1,   /* ... to the minute. */
    WATCH_THEME = 1 << 2,    /* A binding read the theme. */
    WATCH_THEME_TOP = 1 << 3, /* Code outside bindings did: only a reload catches up. */
    WATCH_COMPOSITOR = 1 << 4,
    WATCH_AUDIO = 1 << 5,
    WATCH_BATTERY = 1 << 6,
    WATCH_NETWORK = 1 << 7,
    WATCH_BLUETOOTH = 1 << 8,
    WATCH_NOTIFICATIONS = 1 << 9,
    WATCH_BRIGHTNESS = 1 << 10,
    WATCH_APPS = 1 << 11,
    WATCH_METER = 1 << 12,   /* audio.meter: a peak moved. */
    WATCH_WIFI = 1 << 13,    /* network.networks() and the Wi-Fi state. */
    WATCH_WALLPAPER = 1 << 14,
    WATCH_GALLERY = 1 << 15, /* The wallpapers found, their hues and thumbnails. */
    WATCH_GREETER = 1 << 16, /* greetd's conversation, in the greeter. */
    WATCH_POLKIT = 1 << 17,  /* A polkit agent's request. */
    WATCH_ROWS = 1 << 18,    /* A Scroll of items scrolled past the rows it built. */
    WATCH_MEDIA = 1 << 19,   /* The player shown, its track and state. */
    WATCH_SCREEN = 1 << 20,  /* screen.width or .height: what the bars leave of the output. */
    WATCH_CALENDAR = 1 << 21, /* The calendar's collections and items. */
    WATCH_FILES = 1 << 22,   /* fs: a folder an app reads was read again. */
    WATCH_JOBS = 1 << 23,    /* fs: a copy, move or delete went on, asked or finished. */
};

/* For services' Lua functions: what = WATCH_* was read; it counts when a
   binding reads it. */
void script_reads(struct lua_State *L, unsigned what);

/* The screen the current build is for, or NULL (the focused output, or
   outside a build). */
const char *script_screen(struct lua_State *L);

/* Like luaL_error for a service, refusing in a binding: actions are for
   handlers and timers. */
void script_no_binding(struct lua_State *L, const char *what);

/* What it reads that callia.c tells it about. */
unsigned script_watches(const Script *script);

/* The clock or the theme changed: mark the script dirty if it read them. */
void script_touch(Script *script, unsigned what);
/* callia.on_change sources whose services changed: run them, and the
   callbacks of those whose value did. */
bool script_effects_pending(const Script *script);
void script_run_effects(Script *script);

/* When the next timer is due, on the CLOCK_MONOTONIC seconds now_seconds
   gives, or a negative number for none. */
double script_deadline(const Script *script);

/* The descriptors its commands and watched files need polled: fill up to
   max and return how many. Give the same slice to script_events. */
size_t script_pollfds(Script *script, struct pollfd *fds, size_t max);

/* Run what's due: timers, command output, file changes. */
void script_events(Script *script, const struct pollfd *fds, size_t count, double now);

/* An error from a timer or a callback since last asked, or NULL. The string
   is the script's until the next call. */
const char *script_take_error(Script *script);

double now_seconds(void);
bool node_marqueeing(const Node *node);

/* Services: C state components read through Lua tables, each marking
   what a binding read with script_reads and calling services_changed when
   it changes (callia.c builds what read it again). */

struct wl_registry;
struct wl_output;

/* callia.c */
void services_changed(unsigned what);
void app_quit(void);

/* greetd.c: `callia greeter`'s greetd client and the greeter table.
   greetd_start reads login.conf and the sessions, and returns the theme
   login.conf names (the caller's to free), or NULL. */
char *greetd_start(void);
int greetd_fd(void);
/* When callia goes, the theme's exit played, or -1; past it, callia stops. */
double greetd_deadline(void);
void greetd_dispatch(short revents);
/* The theme failed and the fallback took over: why, for greeter.theme_error. */
void greetd_theme_failed(const char *message);
/* Read a theme's metadata.conf (refusing one that needs a newer API) and
   theme.conf; false with why in error. */
bool greetd_theme(const char *directory, char *error, size_t error_size);
/* --check: the api metadata.conf names; options set in theme.conf.user or
   login.conf.d that theme.conf doesn't have (printed, and counted); and
   the made-up state each build is checked in, 0 up, NULL past the last. */
int greetd_theme_api(void);
/* --check -o: decode the pictures a theme asks for, and whether some are
   still decoding. */
void greetd_check_pictures(void);
bool greetd_images_pending(void);
int greetd_check_options(void);
const char *greetd_check_state(int n);
/* The theme's options followed: three descriptors to poll, then whether
   the options are different now, so the theme runs again. */
void greetd_watch_pollfds(struct pollfd *fds);
bool greetd_watch_dispatch(const struct pollfd *fds);
void greetd_finish(void);
void greeter_lua(struct lua_State *L);
/* Once the compositor is bound: login.conf's keyboard and Num Lock. */
void greetd_keyboard(void);
void services_lua(struct lua_State *L);
const char *output_name(struct wl_output *output); /* NULL until it has one. */
/* An xdg-activation token from the user's last key or click, to hand an app
   started now (malloc'd), or NULL. */
char *activation_token(void);
struct wl_seat *callia_seat(void); /* NULL without one. */
struct wl_shm *callia_shm(void);

/* compositor.c: workspaces, the focused window and the layout. */
bool compositor_bind(struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version);
void compositor_output_add(struct wl_output *output);
void compositor_output_remove(struct wl_output *output);
void compositor_finish(void);
void compositor_lua(struct lua_State *L);
/* livia's greeter keyboard (livia-mode-v1 version 4); false without it. */
bool compositor_keyboard_keymap(const char *layout, const char *variant, const char *options);
bool compositor_keyboard_layout(unsigned index);
bool compositor_keyboard_numlock(bool on);
/* Whether windows cover a layer surface (livia-mode-v1 version 5): changed
   is called with 1 or 0 as it changes. NULL without it. */
struct livia_cover_v1;
struct livia_cover_v1 *compositor_cover(struct wl_surface *surface, void (*changed)(void *data, bool covered),
                                        void *data);
void compositor_cover_free(struct livia_cover_v1 *cover);

/* callia.c: the keymap the compositor sent. Layouts by index from 0, the
   one in use, and whether a modifier (XKB_MOD_NAME_CAPS, _NUM) is locked. */
int keyboard_layout_count(void);
const char *keyboard_layout_name(int index);
int keyboard_layout_current(void);
bool keyboard_locked(const char *modifier);
/* A thumbnail of window ID, premultiplied RGBA, from capture.c. */
void compositor_thumbnail(long long id, const unsigned char *pixels, int width, int height);

/* capture.c: window thumbnails through ext-image-copy-capture. */
bool capture_bind(struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version);
bool capture_available(void);
void capture_window(long long id, const char *identifier);
void capture_stop_all(void);
void capture_finish(void);

/* audio.c: the default output's and input's volume and mute. */
bool audio_start(void);
void audio_stop(void);
double audio_deadline(void); /* -1: none. */
void audio_tick(double now);
int audio_fd(void);
void audio_dispatch(void);
void audio_lua(struct lua_State *L);

/* battery.c */
void battery_start(void);
void battery_stop(void);
int battery_fd(void);
double battery_deadline(void);
void battery_dispatch(bool readable, double now);
void battery_lua(struct lua_State *L);

/* ipc.c: `callia msg`. ipc_start returns 1 listening, 0 not (error says
   why, callia goes on), -1 when another callia runs on the display. */
int ipc_start(char *error, size_t error_size);
int ipc_fd(void);
void ipc_dispatch(void);
void ipc_stop(void);
/* The client: send the words, print what went wrong; an exit status. */
int ipc_send(int count, char **words);
/* callia.c: deliver a message; false with why in reply. */
bool components_message(int count, char **words, char *reply, size_t size);
/* callia.send: the same, delivered on the loop's next turn; false when out
   of memory. */
bool components_post(int count, char **words);
/* callia.bounds: a widget's place on its output; false when it isn't shown. */
/* x, y, w, h; the output's w, h; the area its bars leave, x, y, w, h. */
bool component_bounds(const Script *script, const char *id, float out[11]);
/* An app ends after this turn of the loop, its window closed. */
void app_quit(void);

/* apps.c: desktop applications and PATH commands, matched as run does. */
void apps_stop(void);
void apps_lua(struct lua_State *L);

/* status.c: the network and Bluetooth. */
void status_dispatch(double now);
size_t status_pollfds(struct pollfd *fds); /* Fills STATUS_FDS. */
double status_deadline(double now);
void status_stop(void);
bool status_set_brightness(const char *device, uint32_t value); /* logind's SetBrightness, raw. */
void status_lua(struct lua_State *L);
#define STATUS_FDS 2

/* notifications.c: the notification server, and org.desk.Notify. */
void notifications_start(void);
void notifications_stop(void);
void notifications_pollfd(struct pollfd *fd);
double notifications_deadline(void);
void notifications_dispatch(double now);
void notifications_lua(struct lua_State *L);
/* A card from inside callia (reminders): actions are key, label pairs,
   NULL ended ("default" for a click); they come to on_action with tag.
   It stays until it's dismissed or acted on. */
uint32_t notifications_post(const char *app, const char *icon, const char *summary, const char *body,
                            const char *const *actions, bool critical, const char *tag,
                            void (*on_action)(const char *key, const char *tag));

/* media.c: MPRIS players on the session bus, as `media`. */
void media_pollfd(struct pollfd *fd);
double media_deadline(void);
void media_dispatch(double now);
void media_stop(void);
void media_lua(struct lua_State *L);

/* polkit.c: the session's polkit agent (the shell's only). */
void polkit_pollfds(struct pollfd *fds); /* Two: the system bus and the helper. */
double polkit_deadline(void);
void polkit_dispatch(double now, short helper_events);
void polkit_stop(void);
void polkit_lua(struct lua_State *L);

/* wallpaper.c: the wallpaper's state, and wall's control socket. */
void wallpaper_start(void);
void wallpaper_watch(void); /* An app's: read only. */
void wallpaper_stop(void);
void wallpaper_pollfd(struct pollfd *fd);
double wallpaper_deadline(void);
void wallpaper_dispatch(bool readable, double now);
void wallpaper_lua(struct lua_State *L);
/* The wallpaper's path and its mode ("solid" for none), or NULL. */
const char *wallpaper_current(const char **mode);

/* share.c: the user's wallpaper and palette copied where the login screen
   can read them, when the user has a folder there. */
void share_look(void);
extern bool callia_share_login; /* callia.conf's [login] share. */
void share_stop(void);
/* callia.c: wall's palette file, or NULL. */
const char *callia_palette_path(void);

/* gallery.c: the wallpapers for the picker, and decoding on a worker. */
void gallery_start(void (*full_ready)(const char *path, const char *image, const char *map, const char *soft,
                                      const char *error));
void gallery_stop(void);
int gallery_fd(void);
void gallery_dispatch(bool readable);
void gallery_decode(const char *path);
/* [style] blur, 0 to 1, for the frosted glass; true when a backdrop
   already shown was blurred again (its image changed under its name). */
bool gallery_blur(float amount);
void gallery_lua(struct lua_State *L);
void gallery_trim(void); /* Drop thumbnails not drawn for a minute. */

/* anim.c */

typedef struct AnimStore AnimStore;

AnimStore *anim_new(void);
void anim_free(AnimStore *store);

/* The next build comes in fresh: every widget plays its enter. */
void anim_reset(AnimStore *store);

/* Settings from callia.conf: a factor on every duration, and off. */
void anim_settings(double speed, bool enabled);

/* After a build: set each animated property's target from the new tree,
   starting its animation from where it is. Drops what's gone. */
void anim_reconcile(AnimStore *store, Node *root, double now);

/* Move every widget with an exit toward it; false when none has one. */
bool anim_exit(AnimStore *store, double now);
bool anim_exiting(const AnimStore *store);

/* Leaving, and every property with an exit has reached it, whatever else
   is still moving. */
bool anim_exit_done(const AnimStore *store);
/* A removed widget (a ghost) keyed key has played its exit. */
bool anim_left(const AnimStore *store, uint64_t key);

/* Shown again while leaving: the next reconcile brings everything back. */
void anim_cancel_exit(AnimStore *store);

/* The pointer came or went, or a button is held or let go: each widget
   with a NodeStyle takes its own values, then its hovered ones if its key
   is in hovered, then its pressed ones if pressed too, moving there as
   it animates. Return whether any widget changed. */
bool anim_restyle(AnimStore *store, Node *root, const uint64_t *hovered, size_t hovered_count, bool pressed,
                  double now);

/* Step to now and write the current values into the nodes, ready for
   tree_layout. Return whether anything is still moving. */
bool anim_apply(AnimStore *store, Node *root, double now, double scale);

/* render.c */

typedef struct RenderTarget RenderTarget;

/* Start EGL on the Wayland display, or with display NULL on Mesa's
   surfaceless platform for drawing offscreen. */
bool render_init(struct wl_display *display, char *error, size_t error_size);
void render_finish(void);

/* A surface's EGL window, at width × height buffer pixels. */
RenderTarget *render_target_open(struct wl_surface *surface, int width, int height, char *error,
                                 size_t error_size);
void render_target_close(RenderTarget *target);

/* Draw root, already laid out, at scale into target (resized to width ×
   height buffer pixels first). outline draws the urgent color around the
   edge, for a component whose last reload failed. The caller presents the
   window, then calls render_swap. */
/* Where the next surface drawn sits on its output, and the output's size,
   in logical pixels; a width of 0 when unknown. */
void render_set_screen(double x, double y, double width, double height);
/* The colour of the ring around the widget Tab's focus is on. */
void render_ring_color(Color color);
void render_draw(RenderTarget *target, int width, int height, double scale, const Node *root, bool outline,
                 Color outline_color);
bool render_swap(RenderTarget *target);

/* Draw offscreen and return width × height straight RGBA pixels (free them),
   or NULL. */
unsigned char *render_offscreen(int width, int height, double scale, const Node *root);

/* A line of text's size in logical pixels at scale. */
void render_text_size(const char *font, float size, double scale, const char *text, float *width, float *height);
/* The width of text's first length bytes, in logical pixels. */
float render_text_width(const char *font, float size, double scale, const char *text, size_t length);
/* The byte offset of the character boundary nearest x logical pixels in. */
/* A secret Input's text as dots, one per character (malloc'd, or NULL
   when out of memory), and byte offsets between the two. */
char *render_mask(const char *text);
size_t render_mask_offset(const char *text, size_t offset);
size_t render_unmask_offset(const char *text, size_t masked);
size_t render_text_offset(const char *font, float size, double scale, const char *text, float x);

/* calendar.c: cal and todo's store, read when Lua first asks. */
void calendar_pollfd(struct pollfd *fd);
double calendar_deadline(void);
void calendar_dispatch(bool readable, double now);
void calendar_stop(void);
void calendar_lua(struct lua_State *L);
int calendar_command(int argc, char **argv); /* callia todo ... */

/* modules/fs.c: require "fs", an app's folders, read on a worker and watched. */
void fs_preload(struct lua_State *L);
void fs_pollfds(struct pollfd *fds); /* Four. */
double fs_deadline(void);
void fs_dispatch(const struct pollfd *fds, double now);
void fs_stop(void);
void fs_synchronous(void);
void calendar_reminders(void); /* The shell's: it sends the reminders. */
/* callia itself started again, detached (argv[0] is its name); an errno. */
int apps_spawn_self(char *const argv[]);

/* video.c: videos played as images, and their poster frames. */
struct video;
bool video_is(const char *path);
/* The poster frame: RGBA, *pixels to free. */
bool video_poster(const char *path, unsigned char **pixels, int *width, int *height, size_t max_bytes, char *error,
                  size_t size);
struct video *video_open(const char *path);
void video_close(struct video *video);
bool video_take(struct video *video, int *width, int *height,
                void (*upload)(void *data, const unsigned char *pixels, int width, int height), void *data);
bool video_failed(struct video *video);

/* An image's size in pixels, or false when it won't load. */
bool render_image_size(const char *path, int *width, int *height);
/* An image from pixels (premultiplied RGBA, copied) that Image draws by
   its name, which starts with "memory:"; putting a name again replaces it. */
bool render_image_put(const char *name, const unsigned char *pixels, int width, int height);
bool render_image_known(const char *name);
void render_image_drop(const char *name);

/* Drop textures that haven't been drawn for a while. */
void render_trim(void);
double render_image_drawn(const char *name); /* When last drawn, 0 if not. */
/* A font at a size in pixels, kept open (NULL when it won't open). */
struct DeskFont *render_font(const char *pattern, double pixel_size);

/* Text over lines: wrapped, cut with "…", with markup. rich.c. */
typedef struct {
    const char *text; /* One style's piece of a line. */
    const char *font; /* Its pattern, with :bold or :italic. */
    float x, width;   /* Logical pixels from the line's start. */
    int link;         /* Index into the layout's links, or -1. */
    bool underline;
} RichRun;

typedef struct {
    RichRun *runs;
    int run_count;
    float width;
} RichLine;

typedef struct {
    RichLine *lines;
    int line_count;
    float width, height, line_height, ascent; /* Logical pixels. */
    char **links;
    int link_count;
} RichLayout;

/* A layout, kept until it goes unused: width < 0 doesn't wrap, max_lines
   0 has no limit. NULL when out of memory or the font won't open. */
const RichLayout *rich_layout(const char *font, float size, double scale, const char *text, bool markup, float width,
                              int max_lines);
/* A Text that needs one (markup, wrap, max_lines or a newline), or NULL. */
const RichLayout *node_rich(const Node *node, double scale);
/* The link at x, y logical pixels from the layout's corner, or NULL. */
const char *rich_link_at(const RichLayout *layout, float x, float y);
void rich_trim(double now);
void rich_clear(void);

#endif
