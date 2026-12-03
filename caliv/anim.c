#include "caliv.h"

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
    return prop == PROP_RADIUS || prop == PROP_BACKGROUND || prop == PROP_COLOR || prop == PROP_BORDER_COLOR ? 4 : 1;
}

/* How close is done. */
static float epsilon(int prop)
{
    return prop == PROP_OPACITY || prop == PROP_SCALE || (channels(prop) == 4 && prop != PROP_RADIUS) ? 0.002f : 0.05f;
}

static void color_out(Color c, float v[4])
{
    v[0] = c.r, v[1] = c.g, v[2] = c.b, v[3] = c.a;
}

static Color color_in(const float v[4])
{
    float a = v[3] < 0 ? 0 : v[3] > 1 ? 1 : v[3];
    return (Color){v[0], v[1], v[2], a};
}

/* The value the build gave, the animation's target. */
static void prop_read(const Node *node, int prop, float v[4])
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
    }
}

static void prop_write(Node *node, int prop, const float v[4])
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
    }
}

static bool same(const float a[4], const float b[4], int n)
{
    for (int i = 0; i < n; ++i) {
        if (a[i] != b[i])
            return false;
    }
    return true;
}

static void retarget(struct anim *anim, const float target[4], double now)
{
    int n = channels(anim->prop);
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
        prop_read(node, prop, target);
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
        } else {
            anim->spec = spec;
            if (!auto_size && !same(anim->target, target, channels(prop)))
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
    if (anim->spec.kind == ANIM_EASE) {
        double duration = anim->spec.duration / speed;
        double p = duration > 0 ? (now - anim->start) / duration : 1;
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
        prop_write(anim->node, anim->prop, anim->value);
    }
    return active;
}
