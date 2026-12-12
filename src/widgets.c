#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* What a surface keeps for its widgets between builds, by key: the text of
   its Inputs and which one has the keyboard, how far each Scroll is
   scrolled, where each sliding widget was, and the widgets that were
   removed but are still playing their exit (ghosts, carried into each new
   tree until they're done). */

struct field {
    uint64_t key;
    DeskText text;
    char *value;    /* The value the component gave last; a new one replaces what's typed. */
    float scroll_x; /* How far the text is moved left to show the cursor. */
    bool seen;
};

struct scroll {
    uint64_t key;
    float offset, target, velocity;
    float fling;       /* Pixels per second from the touchpad, for momentum. */
    double fling_at;
    uint64_t follow;   /* Hash of the followed id and its place, to follow only when that changes. */
    float view;        /* Its height inside the padding, at the last layout. */
    bool seen;
};

struct slide {
    uint64_t key;
    float x, y;        /* Its place from its parent's corner, last time. */
    float shift[2], velocity[2];
    AnimSpec spec;
    unsigned generation;
};

/* A travel widget: its edges (left, top, right, bottom) last laid out, from
   the surface's corner, and how far each is drawn from there now. */
struct travel {
    uint64_t name;
    float edge[4];       /* As laid out. */
    float carried[2];    /* How far enclosing slides and scrolling drew it from there, then. */
    float offset[4], velocity[4];
    signed char lead[2]; /* Along x and y: +1 the far edge leads, -1 the near one, 0 still. */
    unsigned generation;
};

struct Widgets {
    struct field *fields;
    size_t field_count;
    uint64_t focus; /* The Input with the keyboard; 0 for none. */
    struct scroll *scrolls;
    size_t scroll_count;
    struct slide *slides;
    size_t slide_count, slide_capacity;
    unsigned generation;
    double last;       /* When scrolls last stepped. */
    double slide_last; /* When slides did. */
    struct travel *travels;
    size_t travel_count, travel_capacity;
};

Widgets *widgets_new(void)
{
    return calloc(1, sizeof(Widgets));
}

void widgets_free(Widgets *widgets)
{
    if (!widgets)
        return;
    for (size_t i = 0; i < widgets->field_count; ++i) {
        desk_text_free(&widgets->fields[i].text);
        free(widgets->fields[i].value);
    }
    free(widgets->fields);
    free(widgets->scrolls);
    free(widgets->slides);
    free(widgets->travels);
    free(widgets);
}

static struct field *field_find(Widgets *widgets, uint64_t key)
{
    for (size_t i = 0; i < widgets->field_count; ++i) {
        if (widgets->fields[i].key == key)
            return &widgets->fields[i];
    }
    return NULL;
}

static struct scroll *scroll_find(Widgets *widgets, uint64_t key)
{
    for (size_t i = 0; i < widgets->scroll_count; ++i) {
        if (widgets->scrolls[i].key == key)
            return &widgets->scrolls[i];
    }
    return NULL;
}

/* A set of the keys in a tree, to see what a new build dropped. */
struct keys {
    uint64_t *slots;
    Node **nodes;
    size_t mask;
};

static size_t count_nodes(const Node *node)
{
    size_t count = 1;
    for (int i = 0; i < node->child_count; ++i)
        count += count_nodes(node->children[i]);
    return count;
}

static void keys_add(struct keys *keys, Node *node)
{
    if (!node->ghost) {
        size_t i = (size_t)(node->key * 0x9e3779b97f4a7c15ull >> 17) & keys->mask;
        while (keys->slots[i] && keys->slots[i] != node->key)
            i = (i + 1) & keys->mask;
        keys->slots[i] = node->key;
        keys->nodes[i] = node;
    }
    for (int i = 0; i < node->child_count; ++i)
        keys_add(keys, node->children[i]);
}

static Node *keys_get(const struct keys *keys, uint64_t key)
{
    size_t i = (size_t)(key * 0x9e3779b97f4a7c15ull >> 17) & keys->mask;
    while (keys->slots[i]) {
        if (keys->slots[i] == key)
            return keys->nodes[i];
        i = (i + 1) & keys->mask;
    }
    return NULL;
}

static bool keys_init(struct keys *keys, Node *root)
{
    size_t size = 16;
    while (size < count_nodes(root) * 2)
        size *= 2;
    keys->slots = calloc(size, sizeof *keys->slots);
    keys->nodes = calloc(size, sizeof *keys->nodes);
    keys->mask = size - 1;
    if (!keys->slots || !keys->nodes) {
        free(keys->slots);
        free(keys->nodes);
        return false;
    }
    keys_add(keys, root);
    return true;
}

static void keys_free(struct keys *keys)
{
    free(keys->slots);
    free(keys->nodes);
}

/* Put child into parent's children at index, or at the end. */
static bool insert_child(Tree *tree, Node *parent, Node *child, int index)
{
    Node **children = tree_alloc(tree, sizeof *children * (size_t)(parent->child_count + 1));
    if (!children)
        return false;
    if (index > parent->child_count)
        index = parent->child_count;
    if (index > 0)
        memcpy(children, parent->children, sizeof *children * (size_t)index);
    children[index] = child;
    if (parent->child_count > index)
        memcpy(children + index + 1, parent->children + index, sizeof *children * (size_t)(parent->child_count - index));
    parent->children = children;
    parent->child_count++;
    return true;
}

/* Widgets of old missing from the new tree that have an exit to play (and
   ghosts still playing theirs) go into the new tree where they were, under
   the same parent, as ghosts. */
static void carry_ghosts(Tree *tree, const struct keys *keys, const Node *old_parent)
{
    for (int i = 0; i < old_parent->child_count; ++i) {
        const Node *old = old_parent->children[i];
        Node *kept = old->ghost ? NULL : keys_get(keys, old->key);
        if (kept) {
            carry_ghosts(tree, keys, old);
            continue;
        }
        bool exits = old->anim && old->anim->has_exit;
        Node *parent = keys_get(keys, old_parent->key);
        if (!exits || (old->ghost && old->ghost_done) || !parent || (old->ghost && keys_get(keys, old->key)))
            continue;
        Node *ghost = tree_copy(tree, old);
        if (!ghost)
            continue;
        ghost->ghost = true;
        ghost->ghost_done = false;
        /* Frozen where it was drawn, slide included. */
        ghost->ghost_x = old->x + old->shift_x - old_parent->x;
        ghost->ghost_y = old->y + old->shift_y - old_parent->y;
        ghost->shift_x = ghost->shift_y = 0;
        insert_child(tree, parent, ghost, i);
    }
}

/* Characters from to to chosen, the cursor at to, in a field just made. */
static void select_characters(DeskText *text, int from, int to)
{
    size_t length = strlen(text->text), at[2] = {length, length};
    int want[2] = {from, to};
    for (int k = 0; k < 2; ++k) {
        size_t i = 0;
        for (int n = 0; i < length && n < want[k]; ++n) {
            ++i;
            while (i < length && ((unsigned char)text->text[i] & 0xC0) == 0x80)
                ++i;
        }
        at[k] = i;
    }
    text->anchor = at[0];
    text->cursor = at[1];
}

static void sync_inputs(Widgets *widgets, Tree *tree, Node *node, uint64_t *autofocus, bool *focus_found)
{
    if (node->kind == NODE_INPUT && !node->ghost) {
        struct field *field = field_find(widgets, node->key);
        if (!field) {
            struct field *grown = realloc(widgets->fields, (widgets->field_count + 1) * sizeof *grown);
            if (grown) {
                widgets->fields = grown;
                field = &grown[widgets->field_count++];
                *field = (struct field){.key = node->key};
                desk_text_set(&field->text, node->text ? node->text : "");
                field->value = strdup(node->text ? node->text : "");
                if (node->select_from >= 0)
                    select_characters(&field->text, node->select_from, node->select_to);
            }
        } else if (strcmp(field->value ? field->value : "", node->text ? node->text : "") != 0) {
            /* The component gave a new value: it replaces what's typed. */
            desk_text_set(&field->text, node->text ? node->text : "");
            free(field->value);
            field->value = strdup(node->text ? node->text : "");
        }
        if (field) {
            field->seen = true;
            node->text = tree_strdup(tree, field->text.text);
            node->text_cursor = field->text.cursor;
            node->text_anchor = field->text.anchor;
            node->scroll_x = field->scroll_x;
        }
        if (node->autofocus && !*autofocus)
            *autofocus = node->key;
        if (node->key == widgets->focus)
            *focus_found = true;
    } else if ((node->events & (EVENT_CLICK | EVENT_DRAG)) && !node->ghost && node->key == widgets->focus) {
        *focus_found = true; /* A button or a slider Tab went to. */
    }
    for (int i = 0; i < node->child_count; ++i)
        sync_inputs(widgets, tree, node->children[i], autofocus, focus_found);
}

static void mark_focus(Widgets *widgets, Node *node)
{
    if (node->kind == NODE_INPUT)
        node->focused = node->key == widgets->focus && !node->ghost;
    for (int i = 0; i < node->child_count; ++i)
        mark_focus(widgets, node->children[i]);
}

void widgets_built(Widgets *widgets, Tree *tree, const Tree *old)
{
    Node *root = tree->root;
    if (!root)
        return;
    if (old && old->root) {
        struct keys keys;
        if (keys_init(&keys, root)) {
            carry_ghosts(tree, &keys, old->root);
            keys_free(&keys);
        }
    }
    for (size_t i = 0; i < widgets->field_count; ++i)
        widgets->fields[i].seen = false;
    uint64_t autofocus = 0;
    bool focus_found = false;
    sync_inputs(widgets, tree, root, &autofocus, &focus_found);
    /* Fields whose Input went are forgotten. */
    size_t kept = 0;
    for (size_t i = 0; i < widgets->field_count; ++i) {
        if (widgets->fields[i].seen) {
            widgets->fields[kept++] = widgets->fields[i];
        } else {
            desk_text_free(&widgets->fields[i].text);
            free(widgets->fields[i].value);
        }
    }
    widgets->field_count = kept;
    if (!focus_found)
        widgets->focus = autofocus;
    mark_focus(widgets, root);
}

/* Springs */

/* Step x toward target over dt as spec says (an ease runs as a stiff
   spring: a slide has no fixed start to ease from). */
static bool spring_step(float *x, float *velocity, float target, AnimSpec spec, double dt)
{
    float stiffness = spec.kind == ANIM_SPRING ? spec.stiffness : 400, damping = spec.kind == ANIM_SPRING ? spec.damping : 40;
    double left = dt;
    while (left > 0) {
        double h = left > 1.0 / 240 ? 1.0 / 240 : left;
        float force = stiffness * (target - *x) - damping * *velocity;
        *velocity += (float)(force * h);
        *x += (float)(*velocity * h);
        left -= h;
    }
    if (fabsf(target - *x) < 0.05f && fabsf(*velocity) < 0.5f) {
        *x = target;
        *velocity = 0;
        return false;
    }
    return true;
}

static const AnimSpec scroll_spring = {.kind = ANIM_SPRING, .stiffness = 260, .damping = 32};

/* Before layout */

static Node *find_focusable_id(Node *node, const char *id)
{
    if (node->ghost)
        return NULL;
    if (node->id && strcmp(node->id, id) == 0 &&
        (node->kind == NODE_INPUT || (node->events & (EVENT_CLICK | EVENT_DRAG))))
        return node;
    for (int i = 0; i < node->child_count; ++i) {
        Node *found = find_focusable_id(node->children[i], id);
        if (found)
            return found;
    }
    return NULL;
}

bool widgets_focus_id(Widgets *widgets, Tree *tree, const char *id)
{
    Node *node = tree->root ? find_focusable_id(tree->root, id) : NULL;
    if (!node)
        return false;
    widgets->focus = node->key;
    mark_focus(widgets, tree->root);
    return true;
}

float widgets_start_offset(const Node *node)
{
    /* Two rows above it show, so it's plainly where the list opened. */
    if (!node->virtual_rows || node->start_row <= 0)
        return 0;
    return fmaxf(0, (float)(node->start_row - 2) * (node->row_height + node->gap));
}

static bool apply_scrolls(Widgets *widgets, Node *node, double dt)
{
    bool moving = false;
    if (node->kind == NODE_SCROLL && !node->ghost) {
        struct scroll *scroll = scroll_find(widgets, node->key);
        if (!scroll) {
            struct scroll *grown = realloc(widgets->scrolls, (widgets->scroll_count + 1) * sizeof *grown);
            if (grown) {
                widgets->scrolls = grown;
                scroll = &grown[widgets->scroll_count++];
                *scroll = (struct scroll){.key = node->key};
                scroll->offset = scroll->target = widgets_start_offset(node);
            }
        }
        if (scroll) {
            scroll->seen = true;
            moving |= spring_step(&scroll->offset, &scroll->velocity, scroll->target, scroll_spring, dt);
            node->scroll_y = scroll->offset;
        }
    }
    for (int i = 0; i < node->child_count; ++i)
        moving |= apply_scrolls(widgets, node->children[i], dt);
    return moving;
}

static void ghosts_done(Node *node, const AnimStore *anims)
{
    if (node->ghost && !node->ghost_done && anim_left(anims, node->key))
        node->ghost_done = true;
    for (int i = 0; i < node->child_count; ++i)
        ghosts_done(node->children[i], anims);
}

static bool has_ghosts(const Node *node)
{
    if (node->ghost && !node->ghost_done)
        return true;
    for (int i = 0; i < node->child_count; ++i) {
        if (has_ghosts(node->children[i]))
            return true;
    }
    return false;
}

bool widgets_before_layout(Widgets *widgets, Node *root, const AnimStore *anims, double now)
{
    double dt = widgets->last > 0 ? now - widgets->last : 0;
    dt = dt < 0 ? 0 : dt > 0.1 ? 0.1 : dt;
    widgets->last = now;
    for (size_t i = 0; i < widgets->scroll_count; ++i)
        widgets->scrolls[i].seen = false;
    bool moving = apply_scrolls(widgets, root, dt);
    size_t kept = 0;
    for (size_t i = 0; i < widgets->scroll_count; ++i) {
        if (widgets->scrolls[i].seen)
            widgets->scrolls[kept++] = widgets->scrolls[i];
    }
    widgets->scroll_count = kept;
    if (anims)
        ghosts_done(root, anims);
    return moving || has_ghosts(root);
}

/* After layout */

static Node *find_id(Node *node, const char *id)
{
    if (node->id && !node->ghost && strcmp(node->id, id) == 0)
        return node;
    for (int i = 0; i < node->child_count; ++i) {
        Node *found = find_id(node->children[i], id);
        if (found)
            return found;
    }
    return NULL;
}

static uint64_t follow_hash(const char *id, float place)
{
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char *p = (const unsigned char *)id; *p; ++p)
        hash = (hash ^ *p) * 1099511628211ull;
    return (hash ^ (uint64_t)(int64_t)lroundf(place)) * 1099511628211ull;
}

/* Keep target within the content, and the followed widget in view when
   it changed; true when the offset had to jump (lay out again). */
static bool settle_scroll(Widgets *widgets, Node *node)
{
    struct scroll *scroll = scroll_find(widgets, node->key);
    if (!scroll)
        return false;
    float view = node->h - node->padding[0] - node->padding[2];
    scroll->view = view;
    float most = fmaxf(0, node->content_h - node->h);
    if (node->virtual_rows && node->follow_row >= 0 && node->follow_row < node->virtual_rows) {
        /* A row of a Scroll of items, built or not: its place is known. */
        float pitch = node->row_height + node->gap, top = (float)node->follow_row * pitch;
        uint64_t hash = follow_hash("\x01row", top);
        if (hash != scroll->follow) {
            scroll->follow = hash;
            if (top < scroll->target)
                scroll->target = top;
            else if (top + node->row_height > scroll->target + view)
                scroll->target = top + node->row_height - view;
        }
    } else if (node->follow) {
        Node *item = find_id(node, node->follow);
        if (item && item != node) {
            float top = item->y - (node->y + node->padding[0]) + node->scroll_y;
            uint64_t hash = follow_hash(node->follow, top);
            if (hash != scroll->follow) {
                scroll->follow = hash;
                if (top < scroll->target)
                    scroll->target = top;
                else if (top + item->h > scroll->target + view)
                    scroll->target = top + item->h - view;
            }
        }
    }
    scroll->target = fminf(fmaxf(scroll->target, 0), most);
    if (scroll->offset > most || scroll->offset < 0) {
        scroll->offset = fminf(fmaxf(scroll->offset, 0), most);
        scroll->velocity = 0;
        node->scroll_y = scroll->offset;
        return true;
    }
    /* Items: the rows on the way are all built, and a jump may be over
       thousands. It starts two screens from where it ends. */
    float far = scroll->target - scroll->offset, longest = 2 * view;
    if (node->virtual_rows && view > 0 && fabsf(far) > longest) {
        scroll->offset = scroll->target - copysignf(longest, far);
        node->scroll_y = scroll->offset;
        return true;
    }
    return false;
}

static void settle_input(Widgets *widgets, Node *node, double scale)
{
    struct field *field = field_find(widgets, node->key);
    if (!field)
        return;
    const char *real = field->text.text;
    char *masked = node->secret ? render_mask(real) : NULL;
    const char *text = masked ? masked : real;
    size_t at = masked ? render_mask_offset(real, field->text.cursor) : field->text.cursor;
    float width = node->w - node->padding[1] - node->padding[3] - 2;
    float cursor = render_text_width(node->font, node->size, scale, text, at);
    float total = render_text_width(node->font, node->size, scale, text, strlen(text));
    free(masked);
    float shift = field->scroll_x;
    if (cursor - shift > width)
        shift = cursor - width;
    if (cursor - shift < 0)
        shift = cursor;
    if (total - shift < width)
        shift = fmaxf(0, total - width);
    field->scroll_x = shift;
    node->scroll_x = shift;
}

static struct slide *slide_get(Widgets *widgets, uint64_t key, bool *created)
{
    *created = false;
    for (size_t i = 0; i < widgets->slide_count; ++i) {
        if (widgets->slides[i].key == key)
            return &widgets->slides[i];
    }
    if (widgets->slide_count == widgets->slide_capacity) {
        size_t capacity = widgets->slide_capacity ? widgets->slide_capacity * 2 : 32;
        struct slide *grown = realloc(widgets->slides, capacity * sizeof *grown);
        if (!grown)
            return NULL;
        widgets->slides = grown;
        widgets->slide_capacity = capacity;
    }
    struct slide *slide = &widgets->slides[widgets->slide_count++];
    *slide = (struct slide){.key = key};
    *created = true;
    return slide;
}

/* A widget that slides: when its place in its parent changed since the
   last layout, it's drawn from where it was and springs to the new place. */
static bool slide(Widgets *widgets, Node *node, const Node *parent, double dt)
{
    float x = node->x - parent->x, y = node->y - parent->y;
    if (parent->kind == NODE_SCROLL)
        y += parent->scroll_y; /* Scrolling isn't moving. */
    bool created;
    struct slide *state = slide_get(widgets, node->key, &created);
    if (!state)
        return false;
    state->generation = widgets->generation;
    state->spec = node->anim->position;
    if (!created && (fabsf(x - state->x) > 0.01f || fabsf(y - state->y) > 0.01f)) {
        state->shift[0] += state->x - x;
        state->shift[1] += state->y - y;
    }
    state->x = x, state->y = y;
    bool moving = false;
    for (int i = 0; i < 2; ++i) {
        if (state->shift[i] != 0 || state->velocity[i] != 0)
            moving |= spring_step(&state->shift[i], &state->velocity[i], 0, state->spec, dt);
    }
    node->shift_x = state->shift[0];
    node->shift_y = state->shift[1];
    return moving;
}

/* Travel */

static struct travel *travel_get(Widgets *widgets, uint64_t name, bool *created)
{
    *created = false;
    for (size_t i = 0; i < widgets->travel_count; ++i) {
        if (widgets->travels[i].name == name)
            return &widgets->travels[i];
    }
    if (widgets->travel_count == widgets->travel_capacity) {
        size_t capacity = widgets->travel_capacity ? widgets->travel_capacity * 2 : 8;
        struct travel *grown = realloc(widgets->travels, capacity * sizeof *grown);
        if (!grown)
            return NULL;
        widgets->travels = grown;
        widgets->travel_capacity = capacity;
    }
    struct travel *travel = &widgets->travels[widgets->travel_count++];
    *travel = (struct travel){.name = name};
    *created = true;
    return travel;
}

static void move_subtree(Node *node, float dx, float dy)
{
    for (int i = 0; i < node->child_count; ++i) {
        Node *child = node->children[i];
        child->x += dx, child->y += dy;
        move_subtree(child, dx, dy);
    }
}

/* Drawn with each edge offset from where layout put it; the children go with its middle. */
static void travel_place(Node *node, const struct travel *travel)
{
    const float *o = travel->offset;
    if (o[0] == 0 && o[1] == 0 && o[2] == 0 && o[3] == 0)
        return;
    float w = node->w + o[2] - o[0], h = node->h + o[3] - o[1];
    node->x += o[0], node->y += o[1];
    node->w = w > 0 ? w : 0, node->h = h > 0 ? h : 0;
    move_subtree(node, (o[0] + o[2]) / 2, (o[1] + o[3]) / 2);
}

/* A widget with travel: when the one of that name was drawn elsewhere last
   time (another parent, another size), its edges spring from there. The
   edge it moves towards leads and the one behind follows on a softer
   spring, so it stretches on the way and gathers up when it lands, as
   Material 3 Expressive's indicators do. */
static bool travel_step(Widgets *widgets, Node *node, float carried_x, float carried_y, double dt)
{
    bool created;
    struct travel *travel = travel_get(widgets, node->travel, &created);
    if (!travel)
        return false;
    travel->generation = widgets->generation;
    /* A new place in the layout is a travel, from where it was drawn to
       where it's drawn now: the enclosing widgets' slides at that moment
       count (a button sliding away carries it, it doesn't travel), and so
       does scrolling (scrolling isn't travelling). Afterwards their slides
       just carry it. */
    float edge[4] = {node->x, node->y, node->x + node->w, node->y + node->h};
    float carried[2] = {carried_x, carried_y};
    if (!created) {
        bool moved = false;
        for (int i = 0; i < 4; ++i)
            moved |= fabsf(edge[i] - travel->edge[i]) > 0.01f;
        if (moved) {
            float toward[2] = {0, 0};
            for (int i = 0; i < 4; ++i) {
                float was = travel->edge[i] + travel->carried[i % 2], is = edge[i] + carried[i % 2];
                travel->offset[i] += was - is;
                toward[i % 2] += is - was;
            }
            for (int axis = 0; axis < 2; ++axis) {
                if (fabsf(toward[axis]) > 0.01f)
                    travel->lead[axis] = toward[axis] > 0 ? 1 : -1;
            }
        }
    }
    memcpy(travel->edge, edge, sizeof edge);
    memcpy(travel->carried, carried, sizeof carried);

    AnimSpec spec = node->anim && node->anim->travel.kind != ANIM_NONE
                        ? node->anim->travel
                        : (AnimSpec){.kind = ANIM_SPRING, .stiffness = 520, .damping = 38};
    if (spec.kind != ANIM_SPRING) /* An ease: a stiff spring, as for slides. */
        spec = (AnimSpec){.kind = ANIM_SPRING, .stiffness = 400, .damping = 40};
    /* The trailing edge on a spring about half as stiff, damped alike. */
    AnimSpec trail = spec;
    trail.stiffness = spec.stiffness * 0.45f;
    trail.damping = spec.damping * sqrtf(0.45f);

    bool moving = false;
    for (int i = 0; i < 4; ++i) {
        if (travel->offset[i] == 0 && travel->velocity[i] == 0)
            continue;
        int axis = i % 2;
        bool far = i >= 2, leads = travel->lead[axis] == 0 || (travel->lead[axis] > 0) == far;
        moving |= spring_step(&travel->offset[i], &travel->velocity[i], 0, leads ? spec : trail, dt);
    }
    if (!moving)
        travel->lead[0] = travel->lead[1] = 0;
    travel_place(node, travel);
    return moving;
}

static void travel_again(Widgets *widgets, Node *node)
{
    if (node->ghost)
        return;
    if (node->travel) {
        for (size_t i = 0; i < widgets->travel_count; ++i) {
            if (widgets->travels[i].name == node->travel) {
                travel_place(node, &widgets->travels[i]);
                break;
            }
        }
    }
    for (int i = 0; i < node->child_count; ++i)
        travel_again(widgets, node->children[i]);
}

void widgets_travel_again(Widgets *widgets, Node *root)
{
    if (widgets->travel_count)
        travel_again(widgets, root);
}

/* A Scroll of items: the rows in view now or on the way are all built. */
static bool rows_built(const Widgets *widgets, const Node *node)
{
    float top, bottom;
    if (!node->virtual_rows || !widgets_scroll_view(widgets, node->key, &top, &bottom))
        return true;
    float pitch = node->row_height + node->gap;
    int first = (int)floorf(top / pitch), last = (int)ceilf(bottom / pitch);
    if (first < 0)
        first = 0;
    if (last > node->virtual_rows - 1)
        last = node->virtual_rows - 1;
    int low = node->virtual_rows, high = -1;
    for (int i = 0; i < node->child_count; ++i) {
        const Node *row = node->children[i];
        if (row->ghost)
            continue;
        low = row->row_index < low ? row->row_index : low;
        high = row->row_index > high ? row->row_index : high;
    }
    return last < first || (low <= first && high >= last);
}

/* carried_x, carried_y: how far the enclosing widgets' slides draw this one
   from its place, plus the scroll it's under (for travel). */
static int after(Widgets *widgets, Node *node, const Node *parent, double dt, double scale, float carried_x,
                 float carried_y)
{
    int result = 0;
    if (node->ghost)
        return 0;
    if (node->kind == NODE_SCROLL && settle_scroll(widgets, node))
        result |= WIDGETS_RELAYOUT;
    if (node->kind == NODE_SCROLL && !rows_built(widgets, node))
        result |= WIDGETS_ROWS;
    if (node->kind == NODE_INPUT)
        settle_input(widgets, node, scale);
    if (parent && node->anim && node->anim->position.kind != ANIM_NONE && slide(widgets, node, parent, dt))
        result |= WIDGETS_MOVING;
    if (node->travel && travel_step(widgets, node, carried_x, carried_y, dt))
        result |= WIDGETS_MOVING;
    float inside_x = carried_x + node->shift_x;
    float inside_y = carried_y + node->shift_y + (node->kind == NODE_SCROLL ? node->scroll_y : 0);
    for (int i = 0; i < node->child_count; ++i)
        result |= after(widgets, node->children[i], node, dt, scale, inside_x, inside_y);
    return result;
}

int widgets_after_layout(Widgets *widgets, Node *root, double now, double scale)
{
    double dt = widgets->slide_last > 0 ? now - widgets->slide_last : 0;
    dt = dt < 0 ? 0 : dt > 0.1 ? 0.1 : dt;
    widgets->slide_last = now;
    widgets->generation++;
    int result = after(widgets, root, NULL, dt, scale, 0, 0);
    /* Slides of widgets that went are forgotten. */
    size_t kept = 0;
    for (size_t i = 0; i < widgets->slide_count; ++i) {
        if (widgets->slides[i].generation == widgets->generation)
            widgets->slides[kept++] = widgets->slides[i];
    }
    widgets->slide_count = kept;
    kept = 0;
    for (size_t i = 0; i < widgets->travel_count; ++i) {
        if (widgets->travels[i].generation == widgets->generation)
            widgets->travels[kept++] = widgets->travels[i];
    }
    widgets->travel_count = kept;
    return result;
}

/* Input */

static Node *find_key(Node *node, uint64_t key)
{
    if (node->key == key && !node->ghost)
        return node;
    for (int i = 0; i < node->child_count; ++i) {
        Node *found = find_key(node->children[i], key);
        if (found)
            return found;
    }
    return NULL;
}

uint64_t widgets_focus(const Widgets *widgets)
{
    return widgets->focus;
}

/* What Tab stops at, in the order it's drawn: Inputs, and widgets with
   on_click or on_drag (a slider: its on_key moves it) that hold none of their own (a backdrop that closes a panel
   when clicked holds the panel's buttons, so it isn't one). */
static bool focus_stops(Node *node, Node **stops, int *count, int most)
{
    if (node->ghost || node->w <= 0 || node->h <= 0)
        return false;
    bool inner = false;
    for (int i = 0; i < node->child_count; ++i)
        inner |= focus_stops(node->children[i], stops, count, most);
    if (inner)
        return true;
    if (node->kind != NODE_INPUT && !(node->events & (EVENT_CLICK | EVENT_DRAG)))
        return false;
    if (*count < most)
        stops[(*count)++] = node;
    return true;
}

uint64_t widgets_focus_move(Widgets *widgets, Tree *tree, int by)
{
    enum { MOST = 512 };
    Node *stops[MOST];
    int count = 0;
    if (!tree->root)
        return 0;
    focus_stops(tree->root, stops, &count, MOST);
    if (count == 0)
        return 0;
    int at = -1;
    for (int i = 0; i < count; ++i) {
        if (stops[i]->key == widgets->focus)
            at = i;
    }
    if (at < 0)
        at = by > 0 ? 0 : count - 1;
    else
        at = ((at + by) % count + count) % count;
    widgets->focus = stops[at]->key;
    mark_focus(widgets, tree->root);
    return widgets->focus;
}

/* The Scrolls around key's widget, outermost first, and the widget. */
static Node *scrolls_to(Node *node, uint64_t key, Node **scrolls, int *count, int most)
{
    if (node->key == key)
        return node;
    bool scrolling = node->kind == NODE_SCROLL && *count < most;
    if (scrolling)
        scrolls[(*count)++] = node;
    for (int i = 0; i < node->child_count; ++i) {
        Node *found = scrolls_to(node->children[i], key, scrolls, count, most);
        if (found)
            return found;
    }
    if (scrolling)
        --*count;
    return NULL;
}

bool widgets_show(Widgets *widgets, Tree *tree, uint64_t key)
{
    enum { MOST = 16 };
    Node *scrolls[MOST];
    int count = 0;
    Node *item = tree->root ? scrolls_to(tree->root, key, scrolls, &count, MOST) : NULL;
    bool moved = false;
    for (int i = count - 1; item && i >= 0; --i) { /* The innermost first. */
        Node *node = scrolls[i];
        struct scroll *scroll = scroll_find(widgets, node->key);
        if (!scroll || scroll->view <= 0)
            continue;
        const float margin = 8; /* Room for Tab's ring, and a little more. */
        float top = item->y - (node->y + node->padding[0]) + node->scroll_y - margin;
        float bottom = top + item->h + 2 * margin;
        float target = scroll->target;
        if (top < target)
            target = top;
        else if (bottom > target + scroll->view)
            target = bottom - scroll->view;
        target = fminf(fmaxf(target, 0), fmaxf(0, node->content_h - node->h));
        if (target != scroll->target) {
            scroll->target = target;
            moved = true;
        }
    }
    return moved;
}

/* callia.show: the widget with this id scrolled into view. 1 when it was
   (or needs no scrolling), 0 when it isn't there yet or a Scroll it's in
   hasn't been laid out yet: try again next frame. */
int widgets_show_id(Widgets *widgets, Tree *tree, const char *id)
{
    Node *node = tree->root ? find_id(tree->root, id) : NULL;
    if (!node)
        return 0;
    enum { MOST = 16 };
    Node *scrolls[MOST];
    int count = 0;
    if (!scrolls_to(tree->root, node->key, scrolls, &count, MOST))
        return 0;
    for (int i = 0; i < count; ++i) {
        struct scroll *scroll = scroll_find(widgets, scrolls[i]->key);
        if (!scroll || scroll->view <= 0)
            return 0;
    }
    widgets_show(widgets, tree, node->key);
    return 1;
}

void widgets_focus_clear(Widgets *widgets, Tree *tree)
{
    widgets->focus = 0;
    if (tree->root)
        mark_focus(widgets, tree->root);
}

static void show_field(Tree *tree, Node *node, const struct field *field)
{
    node->text = tree_strdup(tree, field->text.text);
    node->text_cursor = field->text.cursor;
    node->text_anchor = field->text.anchor;
}

int widgets_key(Widgets *widgets, Tree *tree, uint32_t sym, unsigned mods, const char *utf8, const char **text)
{
    Node *node = widgets->focus && tree->root ? find_key(tree->root, widgets->focus) : NULL;
    struct field *field = node ? field_find(widgets, node->key) : NULL;
    if (!field)
        return DESK_TEXT_IGNORED;
    int result = desk_text_key(&field->text, sym, mods, utf8);
    if (result != DESK_TEXT_IGNORED)
        show_field(tree, node, field);
    *text = field->text.text;
    return result;
}

void widgets_click(Widgets *widgets, Tree *tree, Node *input, float x, double scale)
{
    struct field *field = field_find(widgets, input->key);
    if (!field)
        return;
    widgets->focus = input->key;
    mark_focus(widgets, tree->root);
    float at = x - input->x - input->padding[3] + field->scroll_x;
    char *masked = input->secret ? render_mask(field->text.text) : NULL;
    size_t offset = render_text_offset(input->font, input->size, scale, masked ? masked : field->text.text, at);
    if (masked)
        offset = render_unmask_offset(field->text.text, offset);
    free(masked);
    desk_text_move_to(&field->text, offset, false);
    show_field(tree, input, field);
}

/* Scrolling */

void widgets_scroll(Widgets *widgets, const Node *node, float pixels, double now)
{
    struct scroll *scroll = scroll_find(widgets, node->key);
    if (!scroll)
        return;
    float most = fmaxf(0, node->content_h - node->h);
    scroll->target = fminf(fmaxf(scroll->target + pixels, 0), most);
    /* The touchpad's speed, for a fling when the fingers lift. */
    double dt = now - scroll->fling_at;
    float speed = dt > 0 && dt < 0.1 ? (float)(pixels / dt) : 0;
    scroll->fling = dt < 0.1 ? scroll->fling * 0.6f + speed * 0.4f : speed;
    scroll->fling_at = now;
}

bool widgets_scroll_view(const Widgets *widgets, uint64_t key, float *top, float *bottom)
{
    for (size_t i = 0; widgets && i < widgets->scroll_count; ++i) {
        const struct scroll *scroll = &widgets->scrolls[i];
        if (scroll->key == key && scroll->view > 0) {
            *top = fminf(scroll->offset, scroll->target);
            *bottom = fmaxf(scroll->offset, scroll->target) + scroll->view;
            return true;
        }
    }
    return false;
}

void widgets_scroll_stop(Widgets *widgets, const Node *node, double now)
{
    struct scroll *scroll = scroll_find(widgets, node->key);
    if (!scroll || now - scroll->fling_at > 0.08)
        return;
    float most = fmaxf(0, node->content_h - node->h);
    scroll->target = fminf(fmaxf(scroll->target + scroll->fling * 0.3f, 0), most);
    scroll->fling = 0;
}
