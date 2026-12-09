/* Blur behind layer surfaces ([effects] blur): what's under callia's bar,
   cards, panels and launcher shows through them blurred, as glass.

   Each frame with something new on an output that has a blurred surface:
   the buffers below the top layer (the wallpaper, the bottom layer, the
   windows) are drawn again at half size into a buffer of livia's own,
   without touching the scene, so a still screen stays still; that is
   blurred with dual Kawase (three passes down to a sixteenth, three back
   up); then, for each blurred surface, the blur is cut to the surface's own
   shape (where it's at least half opaque: its card, not its shadow) into a
   buffer that sits just under it in the scene. Needs the GLES2 renderer;
   with another, nothing is blurred. */
#define _GNU_SOURCE
#include "livia.h"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <drm_fourcc.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/egl.h>
#include <wlr/render/gles2.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>

/* Exported by wlroots 0.20 but not in its installed headers. */
const struct wlr_drm_format_set *wlr_renderer_get_render_formats(struct wlr_renderer *renderer);

#define LEVELS 4      /* The capture at a half, then a quarter, an eighth, a sixteenth. */
#define OFFSET 2.0f   /* The Kawase taps' spread, in texels of each level. */

/* A buffer of livia's own and its GL handles. */
struct target {
    struct wlr_buffer *buffer;
    struct wlr_texture *texture;
    GLuint fbo, tex;
    GLenum kind; /* GL_TEXTURE_2D or GL_TEXTURE_EXTERNAL_OES. */
    int width, height;
};

/* An output's capture and its blur's levels. */
struct blur_output {
    struct wl_list link;
    struct output *output;
    struct target level[LEVELS];
};

/* A blurred surface's piece of the blur, in the scene under it. */
struct blur_surface {
    struct wlr_scene_buffer *node;
    struct target target;
};

static struct wl_list outputs = {&outputs, &outputs};
static bool broken; /* Something the blur needs is missing: stay off. */

/* GL */

enum { PROGRAM_DOWN, PROGRAM_UP, PROGRAM_MASK, PROGRAM_COUNT };
struct program {
    GLuint id;
    GLint pos, tex, mask, half, offset, box;
};
static struct program programs[PROGRAM_COUNT][2][2]; /* [kind][the source external][the mask external] */

static const char *vertex_source = "attribute vec2 pos;\n"
                                   "varying vec2 uv;\n"
                                   "void main() {\n"
                                   "  uv = pos;\n"
                                   "  gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);\n"
                                   "}\n";

/* Dual Kawase, after Marius Bjørge's "Bandwidth-efficient rendering"
   (SIGGRAPH 2015): down, the middle and four corners; up, eight round it. */
static const char *down_source =
    "uniform SAMPLER_A tex;\n"
    "uniform vec2 half;\n"
    "uniform float offset;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "  vec2 o = half * offset;\n"
    "  vec4 sum = texture2D(tex, uv) * 4.0;\n"
    "  sum += texture2D(tex, uv - o);\n"
    "  sum += texture2D(tex, uv + o);\n"
    "  sum += texture2D(tex, uv + vec2(o.x, -o.y));\n"
    "  sum += texture2D(tex, uv - vec2(o.x, -o.y));\n"
    "  gl_FragColor = sum / 8.0;\n"
    "}\n";

static const char *up_source =
    "uniform SAMPLER_A tex;\n"
    "uniform vec2 half;\n"
    "uniform float offset;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "  vec2 o = half * offset;\n"
    "  vec4 sum = texture2D(tex, uv + vec2(-o.x * 2.0, 0.0));\n"
    "  sum += texture2D(tex, uv + vec2(-o.x, o.y)) * 2.0;\n"
    "  sum += texture2D(tex, uv + vec2(0.0, o.y * 2.0));\n"
    "  sum += texture2D(tex, uv + vec2(o.x, o.y)) * 2.0;\n"
    "  sum += texture2D(tex, uv + vec2(o.x * 2.0, 0.0));\n"
    "  sum += texture2D(tex, uv + vec2(o.x, -o.y)) * 2.0;\n"
    "  sum += texture2D(tex, uv + vec2(0.0, -o.y * 2.0));\n"
    "  sum += texture2D(tex, uv + vec2(-o.x, -o.y)) * 2.0;\n"
    "  gl_FragColor = sum / 12.0;\n"
    "}\n";

/* The blur under one surface, where the surface is at least about half
   opaque: box is the surface on the blur, as fractions (x, y, w, h). */
static const char *mask_source =
    "uniform SAMPLER_A tex;\n"
    "uniform SAMPLER_B mask;\n"
    "uniform vec4 box;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "  float a = smoothstep(0.42, 0.58, texture2D(mask, uv).a);\n"
    "  vec3 blur = texture2D(tex, box.xy + uv * box.zw).rgb;\n"
    "  gl_FragColor = vec4(blur, 1.0) * a;\n"
    "}\n";

static GLuint shader(GLenum type, const char *source)
{
    GLuint id = glCreateShader(type);
    glShaderSource(id, 1, &source, NULL);
    glCompileShader(id);
    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetShaderInfoLog(id, sizeof log, NULL, log);
        wlr_log(WLR_ERROR, "livia: blur's shader: %s", log);
        glDeleteShader(id);
        return 0;
    }
    return id;
}

static struct program *program(int kind, bool external_a, bool external_b)
{
    struct program *p = &programs[kind][external_a][external_b];
    if (p->id)
        return p;
    const char *body = kind == PROGRAM_DOWN ? down_source : kind == PROGRAM_UP ? up_source : mask_source;
    char source[2048];
    snprintf(source, sizeof source, "%sprecision mediump float;\n#define SAMPLER_A %s\n#define SAMPLER_B %s\n%s",
             external_a || external_b ? "#extension GL_OES_EGL_image_external : require\n" : "",
             external_a ? "samplerExternalOES" : "sampler2D", external_b ? "samplerExternalOES" : "sampler2D", body);
    GLuint vs = shader(GL_VERTEX_SHADER, vertex_source), fs = shader(GL_FRAGMENT_SHADER, source);
    if (!vs || !fs) {
        broken = true;
        return NULL;
    }
    p->id = glCreateProgram();
    glAttachShader(p->id, vs);
    glAttachShader(p->id, fs);
    glLinkProgram(p->id);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p->id, GL_LINK_STATUS, &ok);
    if (!ok) {
        wlr_log(WLR_ERROR, "%s", "livia: the blur's shaders didn't link");
        glDeleteProgram(p->id);
        p->id = 0;
        broken = true;
        return NULL;
    }
    p->pos = glGetAttribLocation(p->id, "pos");
    p->tex = glGetUniformLocation(p->id, "tex");
    p->mask = glGetUniformLocation(p->id, "mask");
    p->half = glGetUniformLocation(p->id, "half");
    p->offset = glGetUniformLocation(p->id, "offset");
    p->box = glGetUniformLocation(p->id, "box");
    return p;
}

static void bind_texture(GLenum unit, GLenum kind, GLuint tex)
{
    glActiveTexture(unit);
    glBindTexture(kind, tex);
    glTexParameteri(kind, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(kind, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(kind, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(kind, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

/* Draw the whole of `to` with a program, its first texture `from`. */
static void draw(struct program *p, const struct target *to)
{
    static const GLfloat quad[] = {0, 0, 1, 0, 0, 1, 1, 1};
    glBindFramebuffer(GL_FRAMEBUFFER, to->fbo);
    glViewport(0, 0, to->width, to->height);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer((GLuint)p->pos, 2, GL_FLOAT, GL_FALSE, 0, quad);
    glEnableVertexAttribArray((GLuint)p->pos);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray((GLuint)p->pos);
}

/* A pass of Kawase: `from` into `to`. */
static void kawase(int kind, const struct target *from, const struct target *to)
{
    struct program *p = program(kind, from->kind != GL_TEXTURE_2D, false);
    if (!p)
        return;
    glUseProgram(p->id);
    bind_texture(GL_TEXTURE0, from->kind, from->tex);
    glUniform1i(p->tex, 0);
    glUniform2f(p->half, 0.5f / (float)to->width, 0.5f / (float)to->height);
    glUniform1f(p->offset, OFFSET);
    draw(p, to);
}

/* Buffers */

static void target_free(struct target *t)
{
    if (t->texture)
        wlr_texture_destroy(t->texture);
    if (t->buffer)
        wlr_buffer_drop(t->buffer);
    *t = (struct target){0};
}

/* A buffer of livia's own, ARGB8888 in a layout the renderer can both draw
   into and sample: its render formats and its texture formats both (the
   overview's windows use it too). NULL when there's none. */
struct wlr_buffer *blur_buffer_create(int width, int height)
{
    const struct wlr_drm_format_set *render = wlr_renderer_get_render_formats(livia.renderer);
    const struct wlr_drm_format_set *sampled = wlr_renderer_get_texture_formats(livia.renderer, WLR_BUFFER_CAP_DMABUF);
    struct wlr_drm_format_set both = {0}, only = {0};
    const struct wlr_drm_format *format = NULL;
    if (render && sampled) {
        for (size_t i = 0; i < render->len; ++i) {
            if (render->formats[i].format == DRM_FORMAT_ARGB8888) {
                for (size_t m = 0; m < render->formats[i].len; ++m)
                    wlr_drm_format_set_add(&only, DRM_FORMAT_ARGB8888, render->formats[i].modifiers[m]);
            }
        }
        if (wlr_drm_format_set_intersect(&both, &only, sampled))
            format = wlr_drm_format_set_get(&both, DRM_FORMAT_ARGB8888);
    }
    if (!format)
        format = wlr_drm_format_set_get(&only, DRM_FORMAT_ARGB8888);
    struct wlr_buffer *buffer = format ? wlr_allocator_create_buffer(livia.allocator, width, height, format) : NULL;
    wlr_drm_format_set_finish(&both);
    wlr_drm_format_set_finish(&only);
    return buffer;
}

/* A buffer of width × height, drawn into by GL and read as a texture. */
static bool target_make(struct target *t, int width, int height, bool texture)
{
    if (t->buffer && t->width == width && t->height == height)
        return true;
    target_free(t);
    t->buffer = blur_buffer_create(width, height);
    if (!t->buffer) {
        wlr_log(WLR_ERROR, "livia: no buffer for the blur (%d×%d)", width, height);
        broken = true;
        return false;
    }
    t->width = width;
    t->height = height;
    t->fbo = wlr_gles2_renderer_get_buffer_fbo(livia.renderer, t->buffer);
    if (texture) {
        t->texture = wlr_texture_from_buffer(livia.renderer, t->buffer);
        if (!t->texture || !wlr_texture_is_gles2(t->texture)) {
            target_free(t);
            broken = true;
            return false;
        }
        struct wlr_gles2_texture_attribs attribs;
        wlr_gles2_texture_get_attribs(t->texture, &attribs);
        t->tex = attribs.tex;
        t->kind = attribs.target;
    }
    if (!t->fbo) {
        target_free(t);
        broken = true;
        return false;
    }
    return true;
}

/* Outputs */

static struct blur_output *blur_output_of(struct output *output, bool make)
{
    struct blur_output *b;
    wl_list_for_each(b, &outputs, link) {
        if (b->output == output)
            return b;
    }
    if (!make)
        return NULL;
    b = calloc(1, sizeof *b);
    if (!b)
        return NULL;
    b->output = output;
    wl_list_insert(&outputs, &b->link);
    return b;
}

void blur_output_destroy(struct output *output)
{
    struct blur_output *b = blur_output_of(output, false);
    if (!b)
        return;
    for (int i = 0; i < LEVELS; ++i)
        target_free(&b->level[i]);
    wl_list_remove(&b->link);
    free(b);
}

/* Whether a namespace is blurred: [effects] blur, prefixes separated by
   spaces ("callia" for all of callia's). */
bool blur_wants(const char *namespace)
{
    const char *list = livia.config.blur;
    if (!list || !namespace || broken)
        return false;
    size_t length = strlen(namespace);
    for (const char *p = list; *p;) {
        while (*p == ' ' || *p == ',')
            ++p;
        size_t n = strcspn(p, " ,");
        if (n && n <= length && strncmp(p, namespace, n) == 0)
            return true;
        p += n;
    }
    return false;
}

/* The capture: is this buffer below the top layer? */
static bool below_top(struct wlr_scene_buffer *buffer)
{
    for (struct wlr_scene_tree *t = buffer->node.parent; t; t = t->node.parent) {
        for (int i = LAYER_TOP; i < LAYER_COUNT; ++i) {
            if (t == livia.layers[i])
                return false;
        }
    }
    return true;
}

struct capture {
    struct wlr_render_pass *pass;
    struct output *output;
    double scale; /* Layout pixels to the capture's. */
};

static void capture_buffer(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
    struct capture *c = data;
    if (!buffer->node.enabled || !below_top(buffer) || !buffer->buffer)
        return;
    struct wlr_client_buffer *client = wlr_client_buffer_get(buffer->buffer);
    struct wlr_texture *texture = client ? client->texture : buffer->WLR_PRIVATE.texture;
    if (!texture)
        return;
    int w = buffer->dst_width ? buffer->dst_width : buffer->WLR_PRIVATE.buffer_width;
    int h = buffer->dst_height ? buffer->dst_height : buffer->WLR_PRIVATE.buffer_height;
    if (!buffer->dst_width && (buffer->transform & WL_OUTPUT_TRANSFORM_90)) {
        int swap = w;
        w = h;
        h = swap;
    }
    struct wlr_scene_output *so = c->output->scene_output;
    float alpha = buffer->opacity;
    wlr_render_pass_add_texture(c->pass, &(struct wlr_render_texture_options){
        .texture = texture,
        .src_box = buffer->src_box,
        .dst_box = {.x = (int)((sx - so->x) * c->scale), .y = (int)((sy - so->y) * c->scale),
                    .width = (int)(w * c->scale + 0.999), .height = (int)(h * c->scale + 0.999)},
        .alpha = &alpha,
        .transform = buffer->transform,
        .filter_mode = WLR_SCALE_FILTER_BILINEAR,
    });
}

/* Make the GL context current; the old one, to put back. */
struct context {
    EGLDisplay display;
    EGLContext context;
    EGLSurface draw, read;
};

static bool context_enter(struct context *old)
{
    struct wlr_egl *egl = wlr_gles2_renderer_get_egl(livia.renderer);
    old->display = eglGetCurrentDisplay();
    old->context = eglGetCurrentContext();
    old->draw = eglGetCurrentSurface(EGL_DRAW);
    old->read = eglGetCurrentSurface(EGL_READ);
    return eglMakeCurrent(wlr_egl_get_display(egl), EGL_NO_SURFACE, EGL_NO_SURFACE, wlr_egl_get_context(egl));
}

static void context_leave(const struct context *old)
{
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glUseProgram(0);
    glActiveTexture(GL_TEXTURE0);
    glFlush();
    struct wlr_egl *egl = wlr_gles2_renderer_get_egl(livia.renderer);
    if (old->context == EGL_NO_CONTEXT)
        eglMakeCurrent(wlr_egl_get_display(egl), EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    else
        eglMakeCurrent(old->display, old->draw, old->read, old->context);
}

/* Surfaces */

void blur_surface_free(struct blur_surface **surface)
{
    if (!*surface)
        return;
    if ((*surface)->node)
        wlr_scene_node_destroy(&(*surface)->node->node);
    target_free(&(*surface)->target);
    free(*surface);
    *surface = NULL;
}

void blur_surface_hide(struct blur_surface *surface)
{
    if (surface && surface->node && surface->node->node.enabled)
        wlr_scene_node_set_enabled(&surface->node->node, false);
}

/* Only to look at: the pointer goes to the surface above it. */
static bool no_input(struct wlr_scene_buffer *buffer, double *sx, double *sy)
{
    (void)buffer, (void)sx, (void)sy;
    return false;
}

/* This frame's blur under one layer surface, its scene tree `tree`. */
static void blur_one(struct blur_output *b, struct wlr_layer_surface_v1 *layer, struct wlr_scene_tree *tree,
                     struct blur_surface **slot)
{
    struct wlr_surface *surface = layer->surface;
    struct wlr_client_buffer *client = surface->buffer;
    struct wlr_texture *mask = client ? client->texture : NULL;
    int width = surface->current.width, height = surface->current.height;
    if (!mask || !wlr_texture_is_gles2(mask) || width <= 0 || height <= 0) {
        blur_surface_hide(*slot);
        return;
    }
    if (!*slot && !(*slot = calloc(1, sizeof **slot)))
        return;
    struct blur_surface *s = *slot;
    struct wlr_output *wlr_output = b->output->wlr_output;
    int bw = (int)(width * wlr_output->scale + 0.5), bh = (int)(height * wlr_output->scale + 0.5);
    if (!target_make(&s->target, bw, bh, false))
        return;

    /* The surface on the blur, as fractions of the output. */
    int ow, oh;
    wlr_output_effective_resolution(wlr_output, &ow, &oh);
    struct wlr_scene_output *so = b->output->scene_output;
    int lx, ly;
    wlr_scene_node_coords(&tree->node, &lx, &ly);
    struct wlr_gles2_texture_attribs attribs;
    wlr_gles2_texture_get_attribs(mask, &attribs);
    const struct target *blur = &b->level[0];
    struct program *p = program(PROGRAM_MASK, blur->kind != GL_TEXTURE_2D, attribs.target != GL_TEXTURE_2D);
    if (!p)
        return;
    glUseProgram(p->id);
    bind_texture(GL_TEXTURE0, blur->kind, blur->tex);
    glUniform1i(p->tex, 0);
    bind_texture(GL_TEXTURE1, attribs.target, attribs.tex);
    glUniform1i(p->mask, 1);
    glUniform4f(p->box, (float)(lx - so->x) / (float)ow, (float)(ly - so->y) / (float)oh, (float)width / (float)ow,
                (float)height / (float)oh);
    draw(p, &s->target);

    /* In the scene, just under the surface. */
    if (!s->node) {
        s->node = wlr_scene_buffer_create(tree->node.parent, NULL);
        if (!s->node)
            return;
        s->node->point_accepts_input = no_input;
    }
    if (s->node->node.parent != tree->node.parent)
        wlr_scene_node_reparent(&s->node->node, tree->node.parent);
    wlr_scene_node_place_below(&s->node->node, &tree->node);
    wlr_scene_node_set_position(&s->node->node, tree->node.x, tree->node.y);
    wlr_scene_buffer_set_buffer_with_damage(s->node, s->target.buffer, NULL);
    wlr_scene_buffer_set_dest_size(s->node, width, height);
    wlr_scene_node_set_enabled(&s->node->node, true);
}

struct blur_frame {
    struct blur_output *b;
    bool ready; /* The blur's made this frame. */
};

/* layer.c's callback for each layer surface on the output: blurred or not. */
void blur_layer(void *data, struct wlr_layer_surface_v1 *layer, struct wlr_scene_tree *tree, bool shown,
                struct blur_surface **slot)
{
    struct blur_frame *frame = data;
    if (!shown || !frame->ready || !blur_wants(layer->namespace) ||
        layer->current.layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP) {
        blur_surface_hide(*slot);
        return;
    }
    blur_one(frame->b, layer, tree, slot);
}

/* Before the output's frame is drawn: the blur, when something changed. */
void blur_frame(struct output *output)
{
    struct blur_frame frame = {0};
    bool any = livia.config.blur && !broken && wlr_renderer_is_gles2(livia.renderer) && layers_blurred(output);
    if (!any) {
        layers_blur(output, blur_layer, &frame); /* Hide them all. */
        return;
    }
    if (!wlr_scene_output_needs_frame(output->scene_output))
        return;
    struct blur_output *b = blur_output_of(output, true);
    if (!b)
        return;
    struct wlr_output *wlr_output = output->wlr_output;
    int ow, oh;
    wlr_output_effective_resolution(wlr_output, &ow, &oh);
    double scale = wlr_output->scale * 0.5;
    int w = (int)(ow * scale + 0.5), h = (int)(oh * scale + 0.5);
    for (int i = 0; i < LEVELS; ++i) {
        if (!target_make(&b->level[i], w > 1 ? w : 1, h > 1 ? h : 1, true))
            return;
        w /= 2;
        h /= 2;
    }

    /* What's below the top layer, at half size. */
    struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(livia.renderer, b->level[0].buffer, NULL);
    if (!pass)
        return;
    wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
        .box = {.width = b->level[0].width, .height = b->level[0].height},
        .color = {0, 0, 0, 1},
    });
    struct capture capture = {.pass = pass, .output = output, .scale = scale};
    wlr_scene_output_for_each_buffer(output->scene_output, capture_buffer, &capture);
    if (!wlr_render_pass_submit(pass))
        return;

    /* Blurred: down, then back up into the capture's buffer. */
    struct context old;
    if (!context_enter(&old))
        return;
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    for (int i = 1; i < LEVELS; ++i)
        kawase(PROGRAM_DOWN, &b->level[i - 1], &b->level[i]);
    for (int i = LEVELS - 1; i > 0; --i)
        kawase(PROGRAM_UP, &b->level[i], &b->level[i - 1]);
    frame.b = b;
    frame.ready = !broken;
    layers_blur(output, blur_layer, &frame);
    context_leave(&old);
}
