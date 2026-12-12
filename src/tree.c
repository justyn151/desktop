#define _GNU_SOURCE
#include <fontconfig/fontconfig.h>

#include "callia.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Arena */

struct chunk {
    struct chunk *next;
    size_t used, size;
    max_align_t data[];
};

struct Arena {
    struct chunk *chunks;
};

void *tree_alloc(Tree *tree, size_t size)
{
    Arena *arena = tree->arena;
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

bool tree_init(Tree *tree)
{
    *tree = (Tree){0};
    tree->arena = calloc(1, sizeof *tree->arena);
    return tree->arena != NULL;
}

void tree_free(Tree *tree)
{
    if (tree->arena) {
        for (struct chunk *chunk = tree->arena->chunks, *next; chunk; chunk = next) {
            next = chunk->next;
            free(chunk);
        }
        free(tree->arena);
    }
    *tree = (Tree){0};
}

const char *tree_strdup(Tree *tree, const char *text)
{
    size_t length = strlen(text);
    char *copy = tree_alloc(tree, length + 1);
    if (copy)
        memcpy(copy, text, length + 1);
    return copy;
}

void node_defaults(Node *node, enum node_kind kind)
{
    node->kind = kind;
    node->width = node->height = -1;
    node->base_width = node->base_height = -1;
    node->max_width = node->max_height = -1;
    node->fit_w = -1;
    node->opacity = 1;
    node->scale = 1;
    node->reveal = 1;
    node->progress = 1;
    node->reveal_x = node->reveal_y = 0.5f;
    node->origin_x = node->origin_y = 0.5f;
    node->perspective = 1000;
    node->self = -1;
    node->align = kind == NODE_COLUMN || kind == NODE_SCROLL ? ALIGN_STRETCH : ALIGN_CENTER;
    node->justify = ALIGN_START;
    node->grow = kind == NODE_SPACER ? 1 : 0;
    node->start_row = -1;
    node->follow_row = -1;
    node->color = (Color){1, 1, 1, 1};
    node->size = 14;
    node->fit = FIT_CONTAIN;
}

Node *tree_node(Tree *tree, enum node_kind kind, int child_capacity)
{
    Node *node = tree_alloc(tree, sizeof *node);
    if (!node)
        return NULL;
    node_defaults(node, kind);
    if (child_capacity > 0) {
        node->children = tree_alloc(tree, sizeof *node->children * (size_t)child_capacity);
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

/* Layout */

static float clampf(float value, float low, float high)
{
    if (high >= 0 && value > high)
        value = high;
    return value < low ? low : value;
}

/* An Input's line: its text's height, and its width for the text or the
   placeholder, whichever is longer, with room for the cursor. */
static void measure_input(Node *node, double scale, float *w, float *h)
{
    float tw = 0, th = 0, pw = 0, ph = 0;
    char *masked = node->secret && node->text && node->text[0] ? render_mask(node->text) : NULL;
    render_text_size(node->font, node->size, scale, masked ? masked : node->text && node->text[0] ? node->text : "Ag",
                     &tw, &th);
    free(masked);
    if (node->placeholder && node->placeholder[0])
        render_text_size(node->font, node->size, scale, node->placeholder, &pw, &ph);
    *w = fmaxf(node->text && node->text[0] ? tw : 0, pw) + 2;
    *h = fmaxf(th, ph);
}

static void measure(Node *node, double scale)
{
    float content_w = 0, content_h = 0;
    switch (node->kind) {
    case NODE_TEXT: {
        const RichLayout *rich = node_rich(node, scale);
        if (rich)
            content_w = rich->width, content_h = rich->height;
        else
            render_text_size(node->font, node->size, scale, node->text, &content_w, &content_h);
        node->text_w = content_w;
        break;
    }
    case NODE_INPUT:
        measure_input(node, scale, &content_w, &content_h);
        break;
    case NODE_IMAGE: {
        int w = 0, h = 0;
        /* fit = "screen" shows the part of the screen behind it, whatever
           its size: it has none of its own, so it can stretch over a
           surface without making it bigger. */
        if (node->fit != FIT_SCREEN && render_image_size(node->image, &w, &h) && w > 0 && h > 0) {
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
    default: {
        int shown = 0;
        bool row = node->kind == NODE_ROW, column = node->kind == NODE_COLUMN || node->kind == NODE_SCROLL;
        for (int i = 0; i < node->child_count; ++i) {
            Node *child = node->children[i];
            if (child->ghost)
                continue; /* Out of the flow: it keeps the size it had. */
            measure(child, scale);
            if (row) {
                content_w += child->measured_w + (shown ? node->gap : 0);
                content_h = fmaxf(content_h, child->measured_h);
            } else if (column) {
                content_h += child->measured_h + (shown ? node->gap : 0);
                content_w = fmaxf(content_w, child->measured_w);
            } else {
                content_w = fmaxf(content_w, child->measured_w);
                content_h = fmaxf(content_h, child->measured_h);
            }
            ++shown;
        }
    }
    }
    if (node->virtual_rows) /* Every row counts, built or not. */
        content_h = node->virtual_rows * node->row_height + (float)(node->virtual_rows - 1) * node->gap;
    float w = node->width >= 0 ? node->width : content_w + node->padding[1] + node->padding[3];
    float h = node->height >= 0 ? node->height : content_h + node->padding[0] + node->padding[2];
    node->measured_w = clampf(w, node->min_width, node->max_width);
    node->measured_h = clampf(h, node->min_height, node->max_height);
}

/* Removed widgets playing their exit go back where they were. */
static void arrange(Node *node, float x, float y, float w, float h);

static void arrange_ghosts(Node *node)
{
    for (int i = 0; i < node->child_count; ++i) {
        Node *child = node->children[i];
        if (child->ghost)
            arrange(child, node->x + child->ghost_x, node->y + child->ghost_y, child->w, child->h);
    }
}

static void arrange(Node *node, float x, float y, float w, float h)
{
    node->x = x, node->y = y, node->w = w, node->h = h;
    if (node->child_count == 0)
        return;
    float left = x + node->padding[3], top = y + node->padding[0];
    float inner_w = fmaxf(0, w - node->padding[1] - node->padding[3]);
    float inner_h = fmaxf(0, h - node->padding[0] - node->padding[2]);

    if (node->kind == NODE_SCROLL && node->virtual_rows) {
        /* Rows of items, each at its place among them all. */
        float pitch = node->row_height + node->gap;
        for (int i = 0; i < node->child_count; ++i) {
            Node *child = node->children[i];
            if (child->ghost)
                continue;
            enum align align = child->self >= 0 ? (enum align)child->self : node->align;
            float cw = align == ALIGN_STRETCH && child->width < 0 ? clampf(inner_w, child->min_width, child->max_width)
                                                                   : child->measured_w;
            float offset = align == ALIGN_CENTER ? (inner_w - cw) / 2 : align == ALIGN_END ? inner_w - cw : 0;
            arrange(child, left + offset, top - node->scroll_y + (float)child->row_index * pitch, cw, node->row_height);
        }
        node->content_h = (float)node->virtual_rows * pitch - node->gap + node->padding[0] + node->padding[2];
        arrange_ghosts(node);
        return;
    }
    if (node->kind == NODE_SCROLL) {
        /* A column at its children's own heights, moved up by the scroll. */
        float position = top - node->scroll_y, content = 0;
        int shown = 0;
        for (int i = 0; i < node->child_count; ++i) {
            Node *child = node->children[i];
            if (child->ghost)
                continue;
            if (shown++)
                position += node->gap, content += node->gap;
            enum align align = child->self >= 0 ? (enum align)child->self : node->align;
            float cw = child->measured_w;
            if (align == ALIGN_STRETCH && child->width < 0)
                cw = clampf(inner_w, child->min_width, child->max_width);
            float offset = align == ALIGN_CENTER ? (inner_w - cw) / 2 : align == ALIGN_END ? inner_w - cw : 0;
            arrange(child, left + offset, position, cw, child->measured_h);
            position += child->measured_h;
            content += child->measured_h;
        }
        node->content_h = content + node->padding[0] + node->padding[2];
        arrange_ghosts(node);
        return;
    }

    if (node->kind != NODE_ROW && node->kind != NODE_COLUMN) {
        for (int i = 0; i < node->child_count; ++i) {
            Node *child = node->children[i];
            if (child->ghost)
                continue;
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
        arrange_ghosts(node);
        return;
    }

    bool row = node->kind == NODE_ROW;
    float main_size = row ? inner_w : inner_h, cross_size = row ? inner_h : inner_w;
    int shown = 0;
    float used = 0, total_grow = 0;
    for (int i = 0; i < node->child_count; ++i) {
        Node *child = node->children[i];
        if (child->ghost)
            continue;
        used += row ? child->measured_w : child->measured_h;
        total_grow += child->grow;
        ++shown;
    }
    used += node->gap * (float)(shown > 0 ? shown - 1 : 0);
    float free_space = main_size - used;
    /* Too much for a column: its Scrolls without a height of their own give
       up room, each by its share, and scroll what no longer fits. */
    float shrinkable = 0;
    for (int i = 0; !row && free_space < 0 && i < node->child_count; ++i) {
        Node *child = node->children[i];
        if (!child->ghost && child->kind == NODE_SCROLL && child->height < 0)
            shrinkable += child->measured_h;
    }
    float position = row ? left : top, spacing = node->gap;
    if (free_space > 0 && total_grow <= 0) {
        if (node->justify == ALIGN_CENTER)
            position += free_space / 2;
        else if (node->justify == ALIGN_END)
            position += free_space;
        else if (node->justify == ALIGN_BETWEEN && shown > 1)
            spacing += free_space / (float)(shown - 1);
    }
    for (int i = 0; i < node->child_count; ++i) {
        Node *child = node->children[i];
        if (child->ghost)
            continue;
        float main = row ? child->measured_w : child->measured_h;
        if (free_space > 0 && total_grow > 0)
            main += free_space * child->grow / total_grow;
        else if (shrinkable > 0 && child->kind == NODE_SCROLL && child->height < 0)
            main = fmaxf(0, main + free_space * child->measured_h / shrinkable);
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
    arrange_ghosts(node);
}

/* Colours animate premultiplied: a transparent colour is nothing,
   whatever its RGB, so fading from style.clear (the foreground at alpha 0)
   to a dark hover doesn't pass through a half-transparent light grey. */
static void color_out(Color c, float v[4])
{
    v[0] = c.r * c.a, v[1] = c.g * c.a, v[2] = c.b * c.a, v[3] = c.a;
}

static float unit(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

static Color color_in(const float v[4])
{
    float a = unit(v[3]);
    if (a <= 0.0001f)
        return (Color){0, 0, 0, 0};
    return (Color){unit(v[0] / a), unit(v[1] / a), unit(v[2] / a), a};
}

#define PI_F 3.14159265f
/* Material 3 Expressive's shape library, as distances: name, kind, sides,
   depth (or a polygon's corner radius), softness (a polygon's
   circumradius), turn. */
const ShapeSpec shapes[] = {
    {"rect", 0, 0, 0, 0, 0},
    {"circle", 1, 0, 0, 0, 0},
    {"pill", 5, 0, 0, 0, 0},
    {"square", 4, 4, 0.3f, 1.41421356f, 0},
    {"diamond", 4, 4, 0.2f, 1, PI_F / 4},
    {"triangle", 4, 3, 0.22f, 0, PI_F / 2},
    {"pentagon", 4, 5, 0.2f, 0, PI_F / 2},
    {"hexagon", 4, 6, 0.2f, 1, PI_F / 6},
    {"cookie4", 2, 4, 0.2f, 0.35f, PI_F / 4},
    {"cookie6", 2, 6, 0.14f, 0.3f, 0},
    {"cookie7", 2, 7, 0.13f, 0.3f, -PI_F / 2},
    {"cookie9", 2, 9, 0.11f, 0.3f, -PI_F / 2},
    {"cookie12", 2, 12, 0.08f, 0.3f, 0},
    {"clover4", 2, 4, 0.3f, 0.16f, PI_F / 4},
    {"clover8", 2, 8, 0.22f, 0.12f, 0},
    {"flower", 2, 8, 0.16f, 0.4f, 0},
    {"sunny", 3, 8, 0.1f, 0.25f, 0},
    {"very_sunny", 3, 8, 0.18f, 0.2f, 0},
    {"burst", 3, 12, 0.17f, 0.14f, 0},
    {"soft_burst", 3, 10, 0.15f, 0.35f, 0},
};
const int shape_count = sizeof shapes / sizeof *shapes;

int shape_index(const char *name)
{
    for (int i = 0; i < shape_count; ++i) {
        if (strcmp(shapes[i].name, name) == 0)
            return i;
    }
    return -1;
}

/* A marquee Text that doesn't fit, so moves. */
bool node_marqueeing(const Node *node)
{
    return node->kind == NODE_TEXT && node->marquee > 0 && !node->wrap && !node->markup && node->text_w > node->w + 0.5f;
}

/* Whether a wave under node travels: its surface draws every frame. */
bool tree_waving(const Node *node)
{
    if (!node || node->ghost_done)
        return false;
    if ((node->kind == NODE_WAVE || node->kind == NODE_ARC) && node->wave_speed != 0 && node->amplitude > 0 &&
        node->opacity > 0)
        return true;
    if (node_marqueeing(node) && node->opacity > 0)
        return true;
    for (int i = 0; i < node->child_count; ++i) {
        if (tree_waving(node->children[i]))
            return true;
    }
    return false;
}

/* Whether a video plays under node: its surface draws as frames come. */
bool tree_playing(const Node *node)
{
    if (!node || node->ghost_done || node->opacity <= 0)
        return false;
    if (node->kind == NODE_IMAGE && video_is(node->image))
        return true;
    for (int i = 0; i < node->child_count; ++i) {
        if (tree_playing(node->children[i]))
            return true;
    }
    return false;
}

/* Draws something of its own, not counting its children. */
static bool draws(const Node *node)
{
    return (node->kind != NODE_BOX && node->kind != NODE_ROW && node->kind != NODE_COLUMN && node->kind != NODE_SPACER) ||
           node->background.a > 0 || node->has_gradient || node->border > 0 || node->shadow.color.a > 0 ||
           node->ring_width > 0 || node->ring;
}

/* In drawing order: *only is the last video seen that hides all before it,
   NULL once something is drawn after it. plain: shown as it is, uncut. */
static void find_only(const Node *node, float w, float h, bool plain, const Node **only)
{
    if (node->ghost_done || node->opacity <= 0.001f || node->w <= 0 || node->h <= 0 || node->scale <= 0)
        return;
    float m[9];
    plain = plain && node->opacity >= 0.999f && node->reveal >= 1 && !node_matrix(node, 1, m) && node->radius[0] <= 0 &&
            node->radius[1] <= 0 && node->radius[2] <= 0 && node->radius[3] <= 0;
    if (draws(node))
        *only = NULL;
    if (plain && node->kind == NODE_IMAGE && node->image && video_is(node->image) && !node->previous &&
        node->shape == 0 && node->shape_from == 0 && node->border <= 0 && node->shadow.color.a <= 0 && node->ring_width <= 0 &&
        !node->ring && (node->fit == FIT_COVER || node->fit == FIT_FILL) && node->x <= 0.5f && node->y <= 0.5f &&
        node->x + node->w >= w - 0.5f && node->y + node->h >= h - 0.5f)
        *only = node;
    for (int i = 0; i < node->child_count; ++i)
        find_only(node->children[i], w, h, plain, only);
}

const Node *tree_only_video(const Node *root, float w, float h)
{
    const Node *only = NULL;
    if (root)
        find_only(root, w, h, true, &only);
    return only;
}

/* The value the build gave: the base size for width and height. */
void node_prop_get(const Node *node, int prop, float v[4])
{
    switch (prop) {
    case PROP_WIDTH: v[0] = node->base_width; break;
    case PROP_HEIGHT: v[0] = node->base_height; break;
    case PROP_OPACITY: v[0] = node->opacity; break;
    case PROP_TRANSLATE_X: v[0] = node->translate_x; break;
    case PROP_TRANSLATE_Y: v[0] = node->translate_y; break;
    case PROP_SCALE: v[0] = node->scale; break;
    case PROP_ROTATION: v[0] = node->rotation; break;
    case PROP_RADIUS: memcpy(v, node->radius, sizeof node->radius); break;
    case PROP_BORDER: v[0] = node->border; break;
    case PROP_BACKGROUND: color_out(node->background, v); break;
    case PROP_COLOR: color_out(node->color, v); break;
    case PROP_BORDER_COLOR: color_out(node->border_color, v); break;
    case PROP_RING: v[0] = node->ring_width; break;
    case PROP_RING_COLOR: color_out(node->ring_color, v); break;
    case PROP_SKEW_X: v[0] = node->skew_x; break;
    case PROP_SKEW_Y: v[0] = node->skew_y; break;
    case PROP_TILT: v[0] = node->tilt; break;
    case PROP_REVEAL: v[0] = node->reveal; break;
    case PROP_FROM: v[0] = node->arc_from; break;
    case PROP_TO: v[0] = node->arc_to; break;
    case PROP_PROGRESS: v[0] = node->progress; break;
    case PROP_WEIGHT: v[0] = node->weight; break;
    case PROP_STRETCH: v[0] = node->stretch; break;
    case PROP_ROUND: v[0] = node->font_round; break;
    case PROP_FILL: v[0] = node->fill; break;
    case PROP_AMPLITUDE: v[0] = node->amplitude; break;
    case PROP_SHAPE: v[0] = node->shape, v[1] = node->shape, v[2] = 1; break;
    }
}

void node_prop_write(Node *node, int prop, const float v[4])
{
    switch (prop) {
    case PROP_WIDTH: node->width = fmaxf(0, v[0]); break;
    case PROP_HEIGHT: node->height = fmaxf(0, v[0]); break;
    case PROP_OPACITY: node->opacity = v[0] < 0 ? 0 : v[0] > 1 ? 1 : v[0]; break;
    case PROP_TRANSLATE_X: node->translate_x = v[0]; break;
    case PROP_TRANSLATE_Y: node->translate_y = v[0]; break;
    case PROP_SCALE: node->scale = fmaxf(0, v[0]); break;
    case PROP_ROTATION: node->rotation = v[0]; break;
    case PROP_RADIUS:
        for (int i = 0; i < 4; ++i)
            node->radius[i] = fmaxf(0, v[i]);
        break;
    case PROP_BORDER: node->border = fmaxf(0, v[0]); break;
    case PROP_BACKGROUND: node->background = color_in(v); break;
    case PROP_COLOR: node->color = color_in(v); break;
    case PROP_BORDER_COLOR: node->border_color = color_in(v); break;
    case PROP_RING: node->ring_width = fmaxf(0, v[0]); break;
    case PROP_RING_COLOR: node->ring_color = color_in(v); break;
    case PROP_SKEW_X: node->skew_x = fmaxf(-80, fminf(80, v[0])); break;
    case PROP_SKEW_Y: node->skew_y = fmaxf(-80, fminf(80, v[0])); break;
    case PROP_TILT: node->tilt = fmaxf(-90, fminf(90, v[0])); break;
    case PROP_REVEAL: node->reveal = fmaxf(0, fminf(1, v[0])); break;
    case PROP_FROM: node->arc_from = v[0]; break;
    case PROP_TO: node->arc_to = v[0]; break;
    case PROP_PROGRESS: node->progress = fmaxf(0, fminf(1, v[0])); break;
    case PROP_AMPLITUDE: node->amplitude = fmaxf(0, v[0]); break;
    case PROP_SHAPE:
        node->shape_from = v[0], node->shape = v[1], node->morph = fmaxf(-0.2f, fminf(1.2f, v[2]));
        break;
    case PROP_WEIGHT:
    case PROP_STRETCH:
    case PROP_ROUND:
    case PROP_FILL: {
        float *field = prop == PROP_WEIGHT ? &node->weight : prop == PROP_STRETCH ? &node->stretch
                       : prop == PROP_ROUND ? &node->font_round : &node->fill;
        float before = *field;
        *field = prop == PROP_WEIGHT    ? fmaxf(0, fminf(1000, v[0]))
                 : prop == PROP_STRETCH ? fmaxf(0, fminf(200, v[0]))
                 : prop == PROP_ROUND   ? fmaxf(-1, fminf(100, v[0]))
                                        : fmaxf(-1, fminf(1, v[0]));
        if (*field != before && node->font_base)
            node_font(node);
        break;
    }
    }
}

/* Every pattern node_font has made, kept for the run: stepping keeps them
   few, and nodes point at them across builds. */
static char **font_patterns;
static size_t font_pattern_count, font_pattern_capacity;

static const char *font_intern(const char *pattern)
{
    for (size_t i = 0; i < font_pattern_count; ++i) {
        if (strcmp(font_patterns[i], pattern) == 0)
            return font_patterns[i];
    }
    if (font_pattern_count == font_pattern_capacity) {
        size_t capacity = font_pattern_capacity ? font_pattern_capacity * 2 : 32;
        char **grown = realloc(font_patterns, capacity * sizeof *grown);
        if (!grown)
            return NULL;
        font_patterns = grown, font_pattern_capacity = capacity;
    }
    char *copy = strdup(pattern);
    if (!copy)
        return NULL;
    return font_patterns[font_pattern_count++] = copy;
}

void node_font(Node *node)
{
    /* Weight in steps of 20, stretch and round in whole units. */
    float weight = node->weight > 0 ? 20 * floorf(node->weight / 20 + 0.5f) : 0;
    float stretch = node->stretch > 0 ? floorf(node->stretch + 0.5f) : 0;
    float round = node->font_round >= 0 ? floorf(node->font_round + 0.5f) : -1;
    float fill = node->fill >= 0 ? floorf(node->fill * 20 + 0.5f) / 20 : -1; /* Steps of 0.05. */
    if (weight == 0 && stretch == 0 && round < 0 && fill < 0 && !node->font_axes) {
        node->font = node->font_base;
        return;
    }
    char axes[320] = "", pattern[768];
    int n = 0;
    if (weight > 0)
        n += snprintf(axes + n, sizeof axes - (size_t)n, "%swght=%g", n ? "," : "", weight);
    if (stretch > 0)
        n += snprintf(axes + n, sizeof axes - (size_t)n, "%swdth=%g", n ? "," : "", stretch);
    if (round >= 0)
        n += snprintf(axes + n, sizeof axes - (size_t)n, "%sROND=%g", n ? "," : "", round);
    if (fill >= 0)
        n += snprintf(axes + n, sizeof axes - (size_t)n, "%sFILL=%g", n ? "," : "", fill);
    if (node->font_axes && n < (int)sizeof axes)
        snprintf(axes + n, sizeof axes - (size_t)n, "%s%s", n ? "," : "", node->font_axes);
    /* fontconfig's weight too, for a font without the axis: its nearest face. */
    char weight_part[32] = "";
    if (weight > 0)
        snprintf(weight_part, sizeof weight_part, ":weight=%d", FcWeightFromOpenType((int)weight));
    snprintf(pattern, sizeof pattern, "%s%s:fontvariations=%s", node->font_base, weight_part, axes);
    const char *interned = font_intern(pattern);
    node->font = interned ? interned : node->font_base;
}

/* A value set while building, such as a hovered override: the base size
   too, so animation starts from it. */
void node_prop_set(Node *node, int prop, const float v[4])
{
    node_prop_write(node, prop, v);
    if (prop == PROP_WIDTH)
        node->base_width = node->width;
    else if (prop == PROP_HEIGHT)
        node->base_height = node->height;
}

/* Copying */

static const char *copy_string(Tree *tree, const char *text)
{
    return text ? tree_strdup(tree, text) : NULL;
}

Node *tree_copy(Tree *tree, const Node *source)
{
    Node *node = tree_alloc(tree, sizeof *node);
    if (!node)
        return NULL;
    memcpy(node, source, sizeof *node); /* Padding too, for CALLIA_CHECK's comparison. */
    node->type = copy_string(tree, source->type);
    node->id = copy_string(tree, source->id);
    node->text = copy_string(tree, source->text);
    node->font = copy_string(tree, source->font);
    node->image = copy_string(tree, source->image);
    node->previous = copy_string(tree, source->previous);
    node->map = copy_string(tree, source->map);
    node->placeholder = copy_string(tree, source->placeholder);
    node->follow = copy_string(tree, source->follow);
    if (source->style) {
        const NodeStyle *from = source->style;
        NodeStyle *style = tree_alloc(tree, sizeof *style);
        int total = from->base_count + from->hovered_count + from->pressed_count;
        StyleValue *values = total ? tree_alloc(tree, sizeof *values * (size_t)total) : NULL;
        if (!style || (total && !values))
            return NULL;
        *style = *from;
        if (total) {
            memcpy(values, from->base, sizeof *values * (size_t)from->base_count);
            memcpy(values + from->base_count, from->hovered, sizeof *values * (size_t)from->hovered_count);
            memcpy(values + from->base_count + from->hovered_count, from->pressed,
                   sizeof *values * (size_t)from->pressed_count);
        }
        style->base = values;
        style->hovered = values ? values + from->base_count : NULL;
        style->pressed = values ? values + from->base_count + from->hovered_count : NULL;
        node->style = style;
    }
    if (source->anim) {
        NodeAnim *anim = tree_alloc(tree, sizeof *anim);
        if (!anim)
            return NULL;
        memcpy(anim, source->anim, sizeof *anim);
        node->anim = anim;
    }
    node->children = NULL;
    if (source->child_count) {
        node->children = tree_alloc(tree, sizeof *node->children * (size_t)source->child_count);
        if (!node->children)
            return NULL;
        for (int i = 0; i < source->child_count; ++i) {
            node->children[i] = tree_copy(tree, source->children[i]);
            if (!node->children[i])
                return NULL;
        }
    }
    return node;
}

/* Hit testing */

/* p in the node's own frame: its translate, scale and rotation about its
   center undone. */
static void mat_multiply(const float a[9], const float b[9], float out[9])
{
    float m[9];
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c)
            m[3 * r + c] = a[3 * r] * b[c] + a[3 * r + 1] * b[3 + c] + a[3 * r + 2] * b[6 + c];
    }
    memcpy(out, m, sizeof m);
}

/* About the box's center: moved, turned, slanted and scaled, the plane
   tilted away first. */
bool node_matrix(const Node *node, double scale, float m[9])
{
    float tx = node->translate_x + node->shift_x, ty = node->translate_y + node->shift_y;
    if (tx == 0 && ty == 0 && node->scale == 1 && node->rotation == 0 && node->skew_x == 0 &&
        node->skew_y == 0 && node->tilt == 0) {
        static const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        memcpy(m, identity, sizeof identity);
        return false;
    }
    float s = (float)scale;
    float cx = (node->x + node->w * node->origin_x) * s, cy = (node->y + node->h * node->origin_y) * s;
    /* Within a turn first: cosf and sinf lose precision far from zero. */
    float angle = fmodf(node->rotation, 360) * (float)M_PI / 180, c = cosf(angle), n = sinf(angle);
    float kx = tanf(node->skew_x * (float)M_PI / 180), ky = tanf(node->skew_y * (float)M_PI / 180);
    float tilt = node->tilt * (float)M_PI / 180;
    float distance = (node->perspective > 0 ? node->perspective : 1000) * s;
    float to[9] = {1, 0, cx + tx * s, 0, 1, cy + ty * s, 0, 0, 1};
    float turn[9] = {c, -n, 0, n, c, 0, 0, 0, 1};
    float slant[9] = {1, kx, 0, ky, 1, 0, 0, 0, 1};
    float size[9] = {node->scale, 0, 0, 0, node->scale, 0, 0, 0, 1};
    /* The plane turned about the vertical axis, x into depth, seen from
       distance: w grows with depth, so the far side is smaller. */
    float lean[9] = {cosf(tilt), 0, 0, 0, 1, 0, sinf(tilt) / distance, 0, 1};
    float from[9] = {1, 0, -cx, 0, 1, -cy, 0, 0, 1};
    mat_multiply(to, turn, m);
    mat_multiply(m, slant, m);
    mat_multiply(m, size, m);
    mat_multiply(m, lean, m);
    mat_multiply(m, from, m);
    return true;
}

/* p in the node's own frame: the inverse of node_matrix. */
static bool untransform(const Node *node, float *x, float *y)
{
    float m[9];
    if (!node_matrix(node, 1, m))
        return true;
    float i[9] = {
        m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
        m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
        m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3],
    };
    float det = m[0] * i[0] + m[1] * i[3] + m[2] * i[6];
    if (fabsf(det) < 1e-9f)
        return false;
    float px = i[0] * *x + i[1] * *y + i[2], py = i[3] * *x + i[4] * *y + i[5], pw = i[6] * *x + i[7] * *y + i[8];
    if (pw / det <= 0)
        return false;
    *x = px / pw, *y = py / pw;
    return true;
}

/* To 1/64 px: an edge that springs into place lands a hair either side of
   the pointer from one frame to the next, and hovering it mustn't flicker. */
static float snap(float v)
{
    return roundf(v * 64) / 64;
}

/* A box that draws nothing and does nothing with the pointer: one only
   holding others in place, such as a Stack's layer that puts a button in
   a corner. The pointer goes through it to what's under it, as through
   empty space; its children still take it. */
static bool see_through(const Node *node)
{
    if (node->kind != NODE_BOX && node->kind != NODE_ROW && node->kind != NODE_COLUMN && node->kind != NODE_SPACER)
        return false;
    return node->background.a <= 0 && !node->has_gradient && (node->border <= 0 || node->border_color.a <= 0) &&
           node->shadow.color.a <= 0 && node->events == 0 && node->cursor == CURSOR_INHERIT && !node->style &&
           !node->styled;
}

static int hit(Node *node, float x, float y, Node **path, int depth, int max)
{
    if (node->ghost || node->opacity <= 0.001f || !untransform(node, &x, &y))
        return 0;
    x = snap(x), y = snap(y);
    bool inside = x >= snap(node->x) && y >= snap(node->y) && x < snap(node->x + node->w) &&
                  y < snap(node->y + node->h);
    if (!inside && node->clip)
        return 0;
    /* The last child is drawn on top: it's hit first. */
    for (int i = node->child_count - 1; i >= 0; --i) {
        if (depth + 1 >= max)
            break;
        int found = hit(node->children[i], x, y, path, depth + 1, max);
        if (found) {
            path[depth] = node;
            return found;
        }
    }
    if (!inside || (depth > 0 && see_through(node)))
        return 0;
    path[depth] = node;
    return depth + 1;
}

static Node *local(Node *node, uint64_t key, float *x, float *y)
{
    if (node->ghost)
        return NULL;
    float lx = *x, ly = *y;
    if (!untransform(node, &lx, &ly))
        return NULL;
    if (node->key == key) {
        *x = lx, *y = ly;
        return node;
    }
    for (int i = 0; i < node->child_count; ++i) {
        float cx = lx, cy = ly;
        Node *found = local(node->children[i], key, &cx, &cy);
        if (found) {
            *x = cx, *y = cy;
            return found;
        }
    }
    return NULL;
}

Node *tree_local(Node *root, uint64_t key, float *x, float *y)
{
    return root ? local(root, key, x, y) : NULL;
}

int tree_hit(Node *root, float x, float y, Node **path, int max)
{
    return root && max > 0 ? hit(root, x, y, path, 0, max) : 0;
}

void tree_restore_sizes(Node *node)
{
    node->width = node->base_width;
    node->height = node->base_height;
    for (int i = 0; i < node->child_count; ++i)
        tree_restore_sizes(node->children[i]);
}

void tree_measure(Node *root, double scale)
{
    measure(root, scale);
}

/* Fitting text into what's left: measuring is bottom-up and knows no
   limit, so a row with a long wrapping text in it can be wider than its
   parent, pushing what comes after it out of sight. From the top, each
   widget is given what its parent can spare; where a row's children are too
   wide, the excess comes off the ones holding a wrapping Text (a widget
   without a width of its own), shared by their widths, and those Texts wrap
   at what they're left. Then measuring again makes them taller. */

static bool mark_shrink(Node *node)
{
    bool can = false;
    if (node->kind == NODE_TEXT)
        can = node->wrap;
    for (int i = 0; i < node->child_count; ++i)
        can |= mark_shrink(node->children[i]);
    node->fit_w = -1;
    node->can_shrink = can && node->width < 0;
    return node->can_shrink;
}

static bool constrain(Node *node, float avail)
{
    if (node->ghost)
        return false;
    /* width = 0 with grow: a share of its row (see the row below), not 0. */
    if (node->width >= 0 && !(node->width == 0 && node->grow > 0))
        avail = node->width;
    if (node->max_width >= 0 && avail > node->max_width)
        avail = node->max_width;
    if (node->kind == NODE_TEXT) {
        if (node->can_shrink && node->measured_w > avail + 0.5f) {
            node->fit_w = fmaxf(avail, 16);
            return true;
        }
        return false;
    }
    bool changed = false;
    float inner = avail - node->padding[1] - node->padding[3];
    if (node->kind == NODE_ROW) {
        float total = 0, shrinkable = 0, total_grow = 0;
        int shown = 0;
        for (int i = 0; i < node->child_count; ++i) {
            Node *child = node->children[i];
            if (child->ghost)
                continue;
            total += child->measured_w + (shown++ ? node->gap : 0);
            if (child->can_shrink)
                shrinkable += child->measured_w;
            total_grow += child->grow;
        }
        float over = total - inner;
        for (int i = 0; i < node->child_count; ++i) {
            Node *child = node->children[i];
            float room = child->measured_w;
            if (over > 0.5f && child->can_shrink && shrinkable > 0)
                room = fmaxf(16, room - over * child->measured_w / shrinkable);
            /* A share (width = 0, grow): what the row has free, by its grow,
               as arrange gives it. */
            if (child->width == 0 && child->grow > 0 && total_grow > 0)
                room = fmaxf(0, -over) * child->grow / total_grow;
            changed |= constrain(child, room);
        }
    } else {
        for (int i = 0; i < node->child_count; ++i)
            changed |= constrain(node->children[i], inner);
    }
    return changed;
}

void tree_layout(Node *root, float width, float height, double scale)
{
    bool shrinks = mark_shrink(root);
    measure(root, scale);
    if (shrinks && width > 0 && constrain(root, width))
        measure(root, scale);
    arrange(root, 0, 0, width > 0 ? width : root->measured_w, height > 0 ? height : root->measured_h);
}
