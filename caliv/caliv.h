#ifndef CALIV_H
#define CALIV_H

/* caliv, the desktop shell: one process that draws the panels on the edge of
   the screen, which are Lua components reloaded when they're saved.

   caliv.c  the Wayland side, outputs, components, surfaces, the loop
   tree.c   Lua: running a component and turning what it returns into nodes;
            layout
   render.c EGL and GLES 2: shapes, text, images, the font and texture caches */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CALIV_VERSION "0.1.0"

struct wl_display;
struct wl_surface;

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
};

typedef struct Node Node;

struct Node {
    enum node_kind kind;
    const char *type; /* As the component wrote it, for messages: "Row". */
    Node **children;
    int child_count;

    /* Size in logical pixels; negative means from the content. */
    float width, height;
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
    float opacity;           /* Multiplies down the tree. */
    bool clip;               /* Cut children to this box (its rectangle). */

    const char *text;        /* Text: UTF-8. */
    const char *font;        /* Fontconfig pattern. */
    float size;              /* Pixels. */
    Color color;

    const char *image;       /* Image: a path, with ~ expanded. */
    enum fit fit;

    /* Layout output, logical pixels relative to the surface. */
    float x, y, w, h;
    float measured_w, measured_h;
};

/* Where a Layer goes: zwlr_layer_surface_v1's settings. */
typedef struct {
    uint32_t layer;     /* ZWLR_LAYER_SHELL_V1_LAYER_*. */
    uint32_t anchor;    /* ZWLR_LAYER_SURFACE_V1_ANCHOR_* bits. */
    int width, height;  /* 0: fill when anchored on both sides, else from the content. */
    int margin[4];      /* Top, right, bottom, left. */
    int exclusive;      /* Exclusive zone; -1 ignores others'. */
    bool exclusive_auto; /* Reserve the surface's own height (or width). */
    const char *output; /* An output's name, "all" or "focused". */
    const char *name_space;
} LayerConfig;

/* What a component produced: its nodes and its layer, in one arena. */
typedef struct Arena Arena;

typedef struct {
    Node *root;
    LayerConfig layer;
    Arena *arena;
} Tree;

/* tree.c */

/* The palette and fonts components see as `theme`. */
typedef struct {
    uint32_t rgb[16];
    const char *names[16];
    int count;
    const char *font;
    float font_size;
    const char *icon_font;
} Theme;

/* Read a component's source (at most 4 MiB, NUL-terminated) to give to
   tree_load. Return it (free it), or NULL with a message in error. */
char *tree_read(const char *path, size_t *length, char *error, size_t error_size);

/* Run a component's source and build its tree. name ("bar.lua") is how
   messages call it. On failure return false with a message in error, naming
   the file and the line where Lua gives one. */
bool tree_load(const char *name, const char *source, size_t length, const Theme *theme, Tree *tree, char *error,
               size_t error_size);

void tree_free(Tree *tree);

/* A tree built in C, such as the error panel: nodes from tree_node, strings
   from tree_strdup, all freed with the tree. */
bool tree_init(Tree *tree);
Node *tree_node(Tree *tree, enum node_kind kind, int child_capacity);
const char *tree_strdup(Tree *tree, const char *text);
void tree_add(Node *parent, Node *child);

/* Measure and place every node for a surface of width × height logical
   pixels drawn at scale. A size of 0 lays out at the content's size; the
   root's size is then in root->w and root->h. */
void tree_layout(Node *root, float width, float height, double scale);

/* Parse "#rgb", "#rrggbb" or "#rrggbbaa". */
bool color_parse(const char *text, Color *color);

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
void render_draw(RenderTarget *target, int width, int height, double scale, const Node *root, bool outline,
                 Color outline_color);
bool render_swap(RenderTarget *target);

/* Draw offscreen and return width × height straight RGBA pixels (free them),
   or NULL. */
unsigned char *render_offscreen(int width, int height, double scale, const Node *root);

/* A line of text's size in logical pixels at scale, and its baseline. */
void render_text_size(const char *font, float size, double scale, const char *text, float *width, float *height);

/* An image's size in pixels, or false when it won't load. */
bool render_image_size(const char *path, int *width, int *height);

/* Drop textures that haven't been drawn for a while. */
void render_trim(void);

#endif
