#include "callia.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* One animated property of one widget. The tree is built again on every
   change; an entry follows its widget across builds by key, so a new target
   starts from wherever the value is. */
struct anim {
    uint64_t key;
    int prop;
    Node *node; /* In the latest build. */
    AnimSpec spec;
    float value[4], velocity[4], target[4], from[4], exit[4];
    double start; /* An ease's start. */
    bool active, has_exit;
    bool auto_size; /* A width or height from the content: the target comes from measuring. */
    bool pending;   /* No value yet: take the first target. */
    unsigned generation;
};

struct AnimStore {
    struct anim *items;
    size_t count, capacity;
    unsigned generation;
    bool exiting;
    double last; /* When it last stepped. */
};

static double speed = 1;
static bool enabled = true;

void anim_settings(double new_speed, bool new_enabled)
{
    speed = new_speed > 0 ? new_speed : 1;
    enabled = new_enabled;
}

AnimStore *anim_new(void)
{
    return calloc(1, sizeof(AnimStore));
}

void anim_free(AnimStore *store)
{
    if (store)
        free(store->items);
    free(store);
}

void anim_reset(AnimStore *store)
{
    store->count = 0;
    store->exiting = false;
}

static int channels(int prop)
{
    return prop == PROP_RADIUS || prop == PROP_BACKGROUND || prop == PROP_COLOR || prop == PROP_BORDER_COLOR ? 4
           : prop == PROP_SHAPE                                                                             ? 3
                                                                                                            : 1;
}

/* How close is done. */
static float epsilon(int prop)
{
    return prop == PROP_OPACITY || prop == PROP_SCALE || prop == PROP_PROGRESS || (channels(prop) == 4 && prop != PROP_RADIUS) ? 0.002f : 0.05f;
}

static bool same(const float a[4], const float b[4], int n)
{
    for (int i = 0; i < n; ++i) {
        if (a[i] != b[i])
            return false;
    }
    return true;
}

/* Whether a target is the one an animation has: a shape's is only where it
   goes (its from and progress are the animation's own). */
static bool same_target(const struct anim *anim, const float target[4])
{
    if (anim->prop == PROP_SHAPE)
        return anim->target[1] == target[1];
    return same(anim->target, target, channels(anim->prop));
}

static void retarget(struct anim *anim, const float target[4], double now)
{
    int n = channels(anim->prop);
    float morph[4];
    if (anim->prop == PROP_SHAPE && !anim->pending) {
        /* A morph from the shape showing (the nearer, when one is under way)
           to the new one, its progress from 0. */
        float showing = anim->value[2] < 0.5f ? anim->value[0] : anim->value[1];
        if (showing == target[1]) {
            morph[0] = morph[1] = target[1], morph[2] = 1, morph[3] = 0;
        } else {
            morph[0] = showing, morph[1] = target[1], morph[2] = 1, morph[3] = 0;
            anim->value[0] = showing, anim->value[1] = target[1], anim->value[2] = 0;
            memset(anim->velocity, 0, sizeof anim->velocity);
        }
        target = morph;
    }
    memcpy(anim->target, target, sizeof anim->target);
    if (anim->pending) {
        memcpy(anim->value, target, sizeof anim->value);
        anim->pending = false;
        anim->active = false;
        return;
    }
    if (same(anim->value, target, n) && same(anim->velocity, (float[4]){0}, n)) {
        anim->active = false;
        return;
    }
    if (!enabled || anim->spec.kind == ANIM_NONE) {
        memcpy(anim->value, target, sizeof anim->value);
        memset(anim->velocity, 0, sizeof anim->velocity);
        anim->active = false;
        return;
    }
    memcpy(anim->from, anim->value, sizeof anim->from);
    anim->start = now;
    anim->active = true;
}

static struct anim *find(AnimStore *store, uint64_t key, int prop)
{
    for (size_t i = 0; i < store->count; ++i) {
        if (store->items[i].key == key && store->items[i].prop == prop)
            return &store->items[i];
    }
    return NULL;
}

static struct anim *add(AnimStore *store)
{
    if (store->count == store->capacity) {
        size_t capacity = store->capacity ? store->capacity * 2 : 64;
        struct anim *grown = realloc(store->items, capacity * sizeof *grown);
        if (!grown)
            return NULL;
        store->items = grown;
        store->capacity = capacity;
    }
    struct anim *anim = &store->items[store->count++];
    memset(anim, 0, sizeof *anim);
    return anim;
}

static void reconcile_node(AnimStore *store, Node *node, double now)
{
    for (int i = 0; i < node->child_count; ++i)
        reconcile_node(store, node->children[i], now);
    const NodeAnim *settings = node->anim;
    if (!settings)
        return;
    for (int prop = 0; prop < PROP_COUNT; ++prop) {
        AnimSpec spec = settings->spec[prop];
        bool has_enter = settings->has_enter >> prop & 1, has_exit = settings->has_exit >> prop & 1;
        if (spec.kind == ANIM_NONE && !has_enter && !has_exit)
            continue;
        if (spec.kind == ANIM_NONE) /* Only an enter or an exit: a short ease. */
            spec = (AnimSpec){.kind = ANIM_EASE, .duration = 0.25f, .bezier = {0.33f, 1, 0.68f, 1}};
        bool auto_size = (prop == PROP_WIDTH && node->base_width < 0) || (prop == PROP_HEIGHT && node->base_height < 0);
        float target[4] = {0};
        node_prop_get(node, prop, target);
        struct anim *anim = find(store, node->key, prop);
        if (!anim) {
            /* New: in from its enter, or straight at its value. */
            anim = add(store);
            if (!anim)
                return;
            anim->key = node->key;
            anim->prop = prop;
            anim->spec = spec;
            if (has_enter) {
                memcpy(anim->value, settings->enter[prop], sizeof anim->value);
                if (!auto_size)
                    retarget(anim, target, now);
            } else if (auto_size) {
                anim->pending = true;
            } else {
                memcpy(anim->value, target, sizeof anim->value);
                memcpy(anim->target, target, sizeof anim->target);
            }
        } else if (node->ghost || (store->exiting && has_exit)) {
            /* Removed, or the surface is leaving: on its way out. A build
               while it leaves (a meter's, 25 times a second) mustn't send
               it back toward its value, or start its ease again. */
            anim->spec = spec;
            if (has_exit && !same_target(anim, settings->exit[prop]))
                retarget(anim, settings->exit[prop], now);
        } else {
            anim->spec = spec;
            if (!auto_size && !same_target(anim, target))
                retarget(anim, target, now);
        }
        anim->node = node;
        anim->auto_size = auto_size;
        anim->has_exit = has_exit;
        if (has_exit)
            memcpy(anim->exit, settings->exit[prop], sizeof anim->exit);
        anim->generation = store->generation;
    }
}

void anim_reconcile(AnimStore *store, Node *root, double now)
{
    store->generation++;
    if (store->last <= 0)
        store->last = now;
    reconcile_node(store, root, now);
    size_t kept = 0;
    for (size_t i = 0; i < store->count; ++i) {
        if (store->items[i].generation == store->generation)
            store->items[kept++] = store->items[i];
    }
    store->count = kept;
    if (store->exiting)
        anim_exit(store, now);
}

bool anim_exit(AnimStore *store, double now)
{
    bool any = false;
    store->exiting = true;
    for (size_t i = 0; i < store->count; ++i) {
        struct anim *anim = &store->items[i];
        if (anim->has_exit) {
            if (!same(anim->target, anim->exit, channels(anim->prop)))
                retarget(anim, anim->exit, now);
            any = true;
        }
    }
    return any;
}

bool anim_left(const AnimStore *store, uint64_t key)
{
    for (size_t i = 0; i < store->count; ++i) {
        const struct anim *anim = &store->items[i];
        if (anim->key == key && anim->has_exit && anim->active)
            return false;
    }
    return true;
}

bool anim_exiting(const AnimStore *store)
{
    return store->exiting;
}

bool anim_exit_done(const AnimStore *store)
{
    if (!store->exiting)
        return false;
    for (size_t i = 0; i < store->count; ++i) {
        if (store->items[i].has_exit && store->items[i].active)
            return false;
    }
    return true;
}

void anim_cancel_exit(AnimStore *store)
{
    store->exiting = false;
}

/* The cubic-bezier curve's y at x, as CSS's timing functions. */
static float bezier(const float p[4], float x)
{
    float x1 = p[0], y1 = p[1], x2 = p[2], y2 = p[3];
    float s = x;
    for (int i = 0; i < 8; ++i) {
        float u = 1 - s;
        float bx = 3 * u * u * s * x1 + 3 * u * s * s * x2 + s * s * s - x;
        float dx = 3 * u * u * x1 + 6 * u * s * (x2 - x1) + 3 * s * s * (1 - x2);
        if (fabsf(bx) < 1e-5f)
            break;
        if (fabsf(dx) < 1e-6f)
            break;
        s -= bx / dx;
        s = s < 0 ? 0 : s > 1 ? 1 : s;
    }
    float u = 1 - s;
    return 3 * u * u * s * y1 + 3 * u * s * s * y2 + s * s * s;
}

static void step(struct anim *anim, double dt, double now)
{
    int n = channels(anim->prop);
    if (!enabled) {
        memcpy(anim->value, anim->target, sizeof anim->value);
        anim->active = false;
        return;
    }
    double waited = now - anim->start - anim->spec.delay / speed;
    if (waited < 0)
        return; /* Still waiting: it holds where it is. */
    if (anim->spec.kind == ANIM_EASE) {
        double duration = anim->spec.duration / speed;
        double p = duration > 0 ? waited / duration : 1;
        if (p >= 1) {
            memcpy(anim->value, anim->target, sizeof anim->value);
            anim->active = false;
            return;
        }
        float y = bezier(anim->spec.bezier, (float)(p < 0 ? 0 : p));
        for (int i = 0; i < n; ++i)
            anim->value[i] = anim->from[i] + (anim->target[i] - anim->from[i]) * y;
        return;
    }
    /* A damped spring, in steps of at most 1/240 s so it stays stable. */
    int steps = (int)ceil(dt * 240);
    if (steps < 1)
        steps = 1;
    if (steps > 240)
        steps = 240;
    float h = (float)(dt / steps), k = anim->spec.stiffness, c = anim->spec.damping;
    for (int s = 0; s < steps; ++s) {
        for (int i = 0; i < n; ++i) {
            float a = -k * (anim->value[i] - anim->target[i]) - c * anim->velocity[i];
            anim->velocity[i] += a * h;
            anim->value[i] += anim->velocity[i] * h;
        }
    }
    float e = epsilon(anim->prop);
    bool done = true;
    for (int i = 0; i < n; ++i) {
        if (fabsf(anim->value[i] - anim->target[i]) > e || fabsf(anim->velocity[i]) > e * 10)
            done = false;
    }
    if (done) {
        memcpy(anim->value, anim->target, sizeof anim->value);
        memset(anim->velocity, 0, sizeof anim->velocity);
        anim->active = false;
    }
}

static const float *style_find(const StyleValue *values, int count, int prop)
{
    for (int i = 0; i < count; ++i) {
        if (values[i].prop == prop)
            return values[i].value;
    }
    return NULL;
}

static bool restyle_node(AnimStore *store, Node *node, const uint64_t *hovered, size_t hovered_count, bool pressed,
                         double now)
{
    bool changed = false;
    for (int i = 0; i < node->child_count; ++i)
        changed |= restyle_node(store, node->children[i], hovered, hovered_count, pressed, now);
    const NodeStyle *style = node->style;
    if (!style || node->ghost)
        return changed;
    bool over = false;
    for (size_t i = 0; i < hovered_count && !over; ++i)
        over = hovered[i] == node->key;
    for (int i = 0; i < style->base_count; ++i) {
        int prop = style->base[i].prop;
        const float *want = style->base[i].value, *value;
        if (over && (value = style_find(style->hovered, style->hovered_count, prop)))
            want = value;
        if (over && pressed && (value = style_find(style->pressed, style->pressed_count, prop)))
            want = value;
        struct anim *anim = find(store, node->key, prop);
        float now_value[4] = {0};
        node_prop_get(node, prop, now_value);
        if (anim && !anim->auto_size ? same_target(anim, want) : same(now_value, want, channels(prop)))
            continue;
        node_prop_set(node, prop, want); /* Where it's going; an animation writes where it's got to. */
        if (anim && !anim->auto_size)
            retarget(anim, want, now);
        changed = true;
    }
    return changed;
}

bool anim_restyle(AnimStore *store, Node *root, const uint64_t *hovered, size_t hovered_count, bool pressed,
                  double now)
{
    if (!root || store->exiting)
        return false;
    if (store->last <= 0)
        store->last = now;
    return restyle_node(store, root, hovered, hovered_count, pressed, now);
}

bool anim_apply(AnimStore *store, Node *root, double now, double scale)
{
    if (store->count == 0)
        return false;
    tree_restore_sizes(root);
    bool sizes = false;
    for (size_t i = 0; i < store->count; ++i)
        sizes |= store->items[i].auto_size;
    if (sizes)
        tree_measure(root, scale);
    double dt = now - store->last;
    dt = dt < 0 ? 0 : dt > 0.1 ? 0.1 : dt;
    dt *= speed;
    store->last = now;
    bool active = false;
    for (size_t i = 0; i < store->count; ++i) {
        struct anim *anim = &store->items[i];
        if (anim->auto_size && !(store->exiting && anim->has_exit)) {
            float measured[4] = {anim->prop == PROP_WIDTH ? anim->node->measured_w : anim->node->measured_h};
            if (anim->pending || anim->target[0] != measured[0])
                retarget(anim, measured, now);
        }
        if (anim->active)
            step(anim, dt, now);
        active |= anim->active;
        node_prop_write(anim->node, anim->prop, anim->value);
    }
    return active;
}
