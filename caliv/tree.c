#define _GNU_SOURCE
#include "caliv.h"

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
    node->opacity = 1;
    node->scale = 1;
    node->self = -1;
    node->align = kind == NODE_COLUMN ? ALIGN_STRETCH : ALIGN_CENTER;
    node->justify = ALIGN_START;
    node->grow = kind == NODE_SPACER ? 1 : 0;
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

void tree_layout(Node *root, float width, float height, double scale)
{
    measure(root, scale);
    arrange(root, 0, 0, width > 0 ? width : root->measured_w, height > 0 ? height : root->measured_h);
}
