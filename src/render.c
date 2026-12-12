#define _GNU_SOURCE
#include "callia.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <wayland-client.h>
#include <wayland-egl.h>

#include <cairo.h>
#include <librsvg/rsvg.h>

#include "desk.h"

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

/* Textures not drawn for this long are dropped by render_trim. */
#define TEXT_SECONDS 30
#define IMAGE_SECONDS 120
#define IMAGE_BYTES (128u << 20)

struct RenderTarget {
    struct wl_egl_window *window;
    EGLSurface surface;
    int width, height;
    bool interval_set;
};

struct font_entry {
    char *pattern;
    double pixel_size;
    DeskFont *font; /* NULL when it wouldn't open; not retried. */
};

struct text_entry {
    char *font;
    double pixel_size;
    char *text;
    GLuint texture;
    int width, height; /* Texture pixels, with pad on every side. */
    int pad;
    int line_height;
    double used;
};

struct image_entry {
    char *path;
    bool failed;
    int width, height;
    /* A wallpaper's map: its subject's middle and size (texture coordinates;
       the size a radius in heights), for the transitions that aim at it. */
    bool has_focus;
    float focus[3];
    unsigned char *pixels; /* Until uploaded. */
    GLuint texture;
    double used;
    struct video *video; /* A video's player (video.c), while it's drawn. */
    int texture_width, texture_height; /* A video's texture, as allocated. */
};

static struct {
    EGLDisplay display;
    EGLConfig config;
    EGLContext context;
    bool surfaceless, es3;
    bool ready; /* Shaders built. */
    GLuint program, quad;
    GLint a_corner;
    GLint u_box, u_view, u_uv, u_rect, u_radius, u_fill, u_fill2, u_dir, u_gradient, u_border, u_border_color,
        u_mode, u_dash, u_wave, u_shape0, u_shape1, u_turn, u_morph, u_texture, u_opacity, u_mx, u_my, u_mw, u_clips, u_view_f, u_old, u_map, u_new_uv, u_old_uv, u_kind,
        u_progress, u_grid, u_focus, u_mapg;
    /* Sand's grains: their program (built when first used; failed: no
       grains), its numbers, and where its uniforms are. */
    GLuint sand, sand_ids;
    bool sand_tried;
    GLint s_id, s_grid, s_count, s_rect, s_view, s_mx, s_my, s_mw, s_progress, s_kind, s_grain, s_new_uv, s_old_uv,
        s_radius, s_opacity, s_focus, s_mapg;
    bool vertex_maps; /* The grains can read the map (gather's order). */
    float matrix[9]; /* The transform in use, for the grains. */
    GLint u_clip_inv[2], u_clip_rect[2], u_clip_radius[2], u_clip_circle[2], u_clip_fade[2];
    int view_width, view_height;

    struct font_entry *fonts;
    size_t font_count;
    struct text_entry *texts;
    size_t text_count, text_capacity;
    struct image_entry *images;
    size_t image_count, image_capacity;
} gl;

/* EGL */

static bool egl_fail(char *error, size_t size, const char *what)
{
    snprintf(error, size, "%s (EGL error 0x%04x)", what, (unsigned)eglGetError());
    return false;
}

bool render_init(struct wl_display *display, char *error, size_t error_size)
{
    gl.surfaceless = display == NULL;
    gl.display = display ? eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, display, NULL)
                         : eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (gl.display == EGL_NO_DISPLAY || !eglInitialize(gl.display, NULL, NULL))
        return egl_fail(error, error_size, "can't start EGL");
    if (!eglBindAPI(EGL_OPENGL_ES_API))
        return egl_fail(error, error_size, "EGL has no OpenGL ES");
    const EGLint attributes[] = {
        EGL_SURFACE_TYPE, gl.surfaceless ? EGL_PBUFFER_BIT : EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE,
    };
    EGLint count = 0;
    if (!eglChooseConfig(gl.display, attributes, &gl.config, 1, &count) || count == 0)
        return egl_fail(error, error_size, "no EGL configuration with 8-bit RGBA and OpenGL ES 2");
    /* ES 3 when there is one: mipmaps for images of any size. */
    const EGLint es3[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
    const EGLint es2[] = {EGL_CONTEXT_MAJOR_VERSION, 2, EGL_NONE};
    gl.context = eglCreateContext(gl.display, gl.config, EGL_NO_CONTEXT, es3);
    gl.es3 = gl.context != EGL_NO_CONTEXT;
    if (!gl.es3)
        gl.context = eglCreateContext(gl.display, gl.config, EGL_NO_CONTEXT, es2);
    if (gl.context == EGL_NO_CONTEXT)
        return egl_fail(error, error_size, "can't create an OpenGL ES context");
    return true;
}

static void texts_clear(void);
static void images_clear(void);

void render_finish(void)
{
    if (gl.display == EGL_NO_DISPLAY || !gl.display)
        return;
    eglMakeCurrent(gl.display, EGL_NO_SURFACE, EGL_NO_SURFACE, gl.context);
    texts_clear();
    images_clear();
    rich_clear();
    for (size_t i = 0; i < gl.font_count; ++i) {
        desk_font_close(gl.fonts[i].font);
        free(gl.fonts[i].pattern);
    }
    free(gl.fonts);
    if (gl.ready) {
        glDeleteProgram(gl.program);
        glDeleteBuffers(1, &gl.quad);
    }
    eglMakeCurrent(gl.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(gl.display, gl.context);
    eglTerminate(gl.display);
    memset(&gl, 0, sizeof gl);
}

RenderTarget *render_target_open(struct wl_surface *surface, int width, int height, char *error, size_t error_size)
{
    RenderTarget *target = calloc(1, sizeof *target);
    if (!target) {
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    target->window = wl_egl_window_create(surface, width, height);
    if (!target->window) {
        snprintf(error, error_size, "can't create the EGL window");
        free(target);
        return NULL;
    }
    target->surface = eglCreatePlatformWindowSurface(gl.display, gl.config, target->window, NULL);
    if (target->surface == EGL_NO_SURFACE) {
        egl_fail(error, error_size, "can't create the EGL surface");
        wl_egl_window_destroy(target->window);
        free(target);
        return NULL;
    }
    target->width = width;
    target->height = height;
    return target;
}

void render_target_close(RenderTarget *target)
{
    if (!target)
        return;
    eglMakeCurrent(gl.display, EGL_NO_SURFACE, EGL_NO_SURFACE, gl.context);
    eglDestroySurface(gl.display, target->surface);
    wl_egl_window_destroy(target->window);
    free(target);
}

/* Shaders */

static const char vertex_source[] =
    "attribute vec2 a_corner;\n"
    "uniform vec4 u_box;\n"  /* The quad: x, y, width, height in buffer pixels. */
    "uniform vec2 u_view;\n"
    "uniform vec4 u_uv;\n"   /* Texture coordinates at the quad's corners. */
    "uniform vec3 u_mx;\n"   /* The transform's rows: screen = (mx·p, my·p) / (mw·p). */
    "uniform vec3 u_my;\n"
    "uniform vec3 u_mw;\n"
    "varying vec2 v_pos;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 p = u_box.xy + a_corner * u_box.zw;\n"
    "    v_pos = p;\n"
    "    v_uv = mix(u_uv.xy, u_uv.zw, a_corner);\n"
    "    vec3 p1 = vec3(p, 1.0);\n"
    "    float w = dot(u_mw, p1);\n"
    "    vec2 ndc = vec2(dot(u_mx, p1), dot(u_my, p1)) / u_view * 2.0 - w;\n"
    "    gl_Position = vec4(ndc.x, -ndc.y, 0.0, w);\n"
    "}\n";

/* One shader for every shape: a rounded rectangle as a signed distance, with
   a border, a gradient, and a texture for text (coverage tinted by u_fill)
   or images (premultiplied RGBA, cut to the rounded shape). */
static const char fragment_source[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "varying vec2 v_pos;\n"
    "varying vec2 v_uv;\n"
    "uniform vec4 u_rect;\n"         /* The shape: x, y, width, height. */
    "uniform vec4 u_radius;\n"       /* Top-left, top-right, bottom-right, bottom-left. */
    "uniform vec4 u_fill;\n"         /* Premultiplied. */
    "uniform vec4 u_fill2;\n"
    "uniform vec2 u_dir;\n"
    "uniform float u_gradient;\n"
    "uniform float u_border;\n"
    "uniform vec4 u_border_color;\n"
    "uniform float u_mode;\n"        /* 0 shape, 1 text, 2 image, 3 shadow (u_border is its sigma), 4 arc. */
    /* Up to two shaped clips, each in its own widget's frame: a rounded
       rectangle (its radius) and a circle (center, radius; < 0 none). */
    "uniform float u_clips;\n"
    "uniform mat3 u_clip_inv[2];\n"
    "uniform vec4 u_clip_rect[2];\n"
    "uniform vec4 u_clip_radius[2];\n"
    "uniform vec3 u_clip_circle[2];\n"
    "uniform vec4 u_clip_fade[2];\n"
    "uniform vec2 u_view_f;\n"
    "uniform sampler2D u_texture;\n"
    "uniform float u_opacity;\n"
    /* Mode 5, an image's transition: the old image, the map (r: edges,
       g: when each pixel is revealed, b: the subject), where each image's
       texture coordinates span, and the progress. */
    "uniform sampler2D u_old;\n"
    "uniform sampler2D u_map;\n"
    "uniform vec4 u_new_uv;\n"
    "uniform vec4 u_old_uv;\n"
    "uniform float u_progress;\n"
    /* Which transition: 0 ink, 1 dust, 2 sketch, 3 pencil, 4 cutout (from
       the subject), 5 to 16 the simple ones (fade to ripple), 17 to 25
       sand (vortex, globe, galaxy, tornado, bloom, drift, hourglass,
       gather, shards), 26 to 35 the subject's again (lift, watercolour,
       focus, spotlight, silhouette, neon, hologram, halftone, glass,
       shadow), 36 peel, 37 origami; negative when there's no map (its
       subject isn't known). */
    "uniform float u_kind;\n"
    "float rounded(vec2 at, vec4 rect, vec4 radius) {\n"
    "    vec2 hs = rect.zw * 0.5;\n"
    "    vec2 p = at - (rect.xy + hs);\n"
    "    vec2 rr = p.x > 0.0 ? radius.yz : radius.xw;\n"
    "    float r = min(p.y > 0.0 ? rr.y : rr.x, min(hs.x, hs.y));\n"
    "    vec2 q = abs(p) - hs + r;\n"
    "    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;\n"
    "}\n"
    /* Material's shapes by distance, in pixels: s is (kind, sides, depth
       or corner radius, softness or circumradius), turn its rotation. Unit
       space: the shape fills the square of the box's shorter side. */
    "uniform vec2 u_dash;\n" /* A dashed border's dash and gap; 0 solid. */
    "uniform vec3 u_wave;\n" /* Amplitude, wavelength (an arc: waves around), phase. */
    "uniform vec4 u_shape0;\n"
    "uniform vec4 u_shape1;\n"
    "uniform vec2 u_turn;\n"
    "uniform float u_morph;\n"
    "float polar(vec4 s, float a) {\n"
    "    float k = s.w;\n"
    "    float w = s.x < 2.5 ? cos(s.y * a * 0.5) : sin(s.y * a * 0.5);\n"
    "    float c = (sqrt(w * w + k * k) - k) / (sqrt(1.0 + k * k) - k);\n"
    /* Bumps: round tops, the soft point in the valleys; rays: the soft
       point at the tips, round valleys. */
    "    return 1.0 - s.z * (s.x < 2.5 ? 1.0 - c : c);\n"
    "}\n"
    "float shape_d(vec4 s, float turn, vec2 p, vec2 hs, float drect) {\n"
    "    if (s.x < 0.5) return drect;\n"
    "    float R = min(hs.x, hs.y);\n"
    "    vec2 q = p / R;\n"
    "    if (s.x > 4.5) {\n"
    "        vec2 b = abs(p) - hs + R;\n"
    "        return length(max(b, 0.0)) + min(max(b.x, b.y), 0.0) - R;\n"
    "    }\n"
    "    float len = length(q);\n"
    "    if (s.x < 1.5) return (len - 1.0) * R;\n"
    "    if (s.x > 3.5) {\n"
    "        float an = 3.14159265 / s.y;\n"
    "        float circ = s.w > 0.0 ? s.w : 2.0 / (1.0 + cos(an));\n"
    "        if (s.w <= 0.0) q.y -= (circ - circ * cos(an)) * 0.5;\n"
    "        float ap = circ * cos(an) - s.z;\n"
    "        float h = ap * tan(an);\n"
    "        float b = mod(atan(q.y, q.x) - turn + an, 2.0 * an) - an;\n"
    "        vec2 e = length(q) * vec2(cos(b), abs(sin(b)));\n"
    "        float dx = e.x - ap;\n"
    "        float d = e.y <= h ? dx : length(vec2(max(dx, 0.0), e.y - h)) + min(dx, 0.0);\n"
    "        return (d - s.z) * R;\n"
    "    }\n"
    "    float a = atan(q.y, q.x) - turn;\n"
    "    float r = polar(s, a);\n"
    "    float dr = (polar(s, a + 0.002) - polar(s, a - 0.002)) / 0.004;\n"
    "    return (len - r) / sqrt(1.0 + dr * dr / max(r * r, 1e-4)) * R;\n"
    "}\n"
    /* Whether a point of a rounded rectangle's border is in a dash: its
       place along the outline, quarter by quarter (mirrored, so the dashes
       meet evenly), a whole number of dashes in each. */
    "float dashed(vec2 p, vec2 hs, float r) {\n"
    "    vec2 a = abs(p);\n"
    "    vec2 q = a - hs + r;\n"
    "    float edge_x = hs.x - r, edge_y = hs.y - r, arc = 1.5707963 * r;\n"
    "    float s = q.x <= 0.0 ? a.x : q.y <= 0.0 ? edge_x + arc + (edge_y - a.y)\n"
    "                                      : edge_x + r * atan(q.x, q.y);\n"
    "    float quarter = edge_x + arc + edge_y;\n"
    "    float n = max(1.0, floor(quarter / (u_dash.x + u_dash.y) + 0.5));\n"
    "    float f = fract(s / quarter * n + u_dash.y / (u_dash.x + u_dash.y) * 0.5);\n"
    "    return step(u_dash.y / (u_dash.x + u_dash.y), f);\n"
    "}\n"
    "float clip_cover(int i, vec2 screen) {\n"
    "    vec3 local = u_clip_inv[i] * vec3(screen, 1.0);\n"
    "    if (local.z <= 0.0) return 0.0;\n"
    "    vec2 at = local.xy / local.z;\n"
    "    float cover = 1.0;\n"
    "    if (u_clip_rect[i].z > 0.0)\n"
    "        cover = clamp(0.5 - rounded(at, u_clip_rect[i], u_clip_radius[i]), 0.0, 1.0);\n"
    /* A Scroll's edges fading where there's more past them: eased, so
       the content thins out rather than stopping at a line. */
    "    if (u_clip_fade[i].x > 0.0)\n"
    "        cover *= smoothstep(0.0, 1.0, clamp((at.y - u_clip_rect[i].y) / u_clip_fade[i].x, 0.0, 1.0));\n"
    "    if (u_clip_fade[i].y > 0.0)\n"
    "        cover *= smoothstep(0.0, 1.0, clamp((u_clip_rect[i].y + u_clip_rect[i].w - at.y) / u_clip_fade[i].y, 0.0, 1.0));\n"
    "    if (u_clip_fade[i].z > 0.0)\n"
    "        cover *= smoothstep(0.0, 1.0, clamp((at.x - u_clip_rect[i].x) / u_clip_fade[i].z, 0.0, 1.0));\n"
    "    if (u_clip_fade[i].w > 0.0)\n"
    "        cover *= smoothstep(0.0, 1.0, clamp((u_clip_rect[i].x + u_clip_rect[i].z - at.x) / u_clip_fade[i].w, 0.0, 1.0));\n"
    "    if (u_clip_circle[i].z >= 0.0)\n"
    "        cover *= clamp(0.5 - (length(at - u_clip_circle[i].xy) - u_clip_circle[i].z), 0.0, 1.0);\n"
    "    return cover;\n"
    "}\n";

/* The waves: a Wave's line and an Arc's ring. */
/* Noise for the wallpaper transitions. */
static const char fragment_noise[] =
    /* Hashes without sin, steady at mediump too (Dave Hoskins'). */
    "float hash12(vec2 p) {\n"
    "    vec3 p3 = fract(vec3(p.xyx) * 0.1031);\n"
    "    p3 += dot(p3, p3.yzx + 33.33);\n"
    "    return fract((p3.x + p3.y) * p3.z);\n"
    "}\n"
    "vec2 hash22(vec2 p) {\n"
    "    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));\n"
    "    p3 += dot(p3, p3.yzx + 33.33);\n"
    "    return fract((p3.xx + p3.yz) * p3.zy);\n"
    "}\n"
    "float vnoise(vec2 p) {\n"
    "    vec2 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(hash12(i), hash12(i + vec2(1.0, 0.0)), f.x),\n"
    "               mix(hash12(i + vec2(0.0, 1.0)), hash12(i + vec2(1.0, 1.0)), f.x), f.y);\n"
    "}\n"
    /* The nearest cell's point (xy) and how far inside it (z: 0 on an edge). */
    "vec3 cells(vec2 x) {\n"
    "    vec2 n = floor(x), fr = fract(x);\n"
    "    float d1 = 8.0, d2 = 8.0;\n"
    "    vec2 c = vec2(0.0);\n"
    "    for (int j = -1; j <= 1; j++) {\n"
    "        for (int i = -1; i <= 1; i++) {\n"
    "            vec2 g = vec2(float(i), float(j));\n"
    "            vec2 o = 0.15 + 0.7 * hash22(n + g);\n"
    "            vec2 r = g + o - fr;\n"
    "            float d = dot(r, r);\n"
    "            if (d < d1) { d2 = d1; d1 = d; c = n + g + o; } else if (d < d2) { d2 = d; }\n"
    "        }\n"
    "    }\n"
    "    return vec3(c, sqrt(d2) - sqrt(d1));\n"
    "}\n";

static const char fragment_waves[] =
    /* An arc's ring, waved: its radius goes up and down u_wave.y times
       around, moving with the phase. */
    "float wavy_ring(vec2 p, float ring, float t) {\n"
    "    float len = length(p);\n"
    "    if (u_wave.x <= 0.0 || len < ring * 0.5) return abs(len - ring) - t * 0.5;\n"
    "    float a = atan(p.x, -p.y);\n"
    "    float r = ring + u_wave.x * sin(u_wave.y * a + u_wave.z);\n"
    "    float slope = u_wave.x * u_wave.y * cos(u_wave.y * a + u_wave.z) / max(len, 1.0);\n"
    "    return abs(len - r) / sqrt(1.0 + slope * slope) - t * 0.5;\n"
    "}\n"
    /* A line across the box: wavy from the start to u_radius.x (pixels),
       then after a gap a flat track to the end; round caps. */
    "vec4 wave_line(vec2 p, vec2 hs) {\n"
    "    float t = u_radius.w, x = p.x + hs.x, end = u_radius.x, half_t = t * 0.5;\n"
    "    float k = 6.2831853 / max(u_wave.y, 1.0);\n"
    "    vec4 color = vec4(0.0);\n"
    "    if (end > t) {\n"
    "        float cx = clamp(x, half_t, end - half_t);\n"
    "        float y = u_wave.x * sin(k * cx + u_wave.z);\n"
    "        float d;\n"
    "        if (x == cx) {\n"
    "            float slope = u_wave.x * k * cos(k * cx + u_wave.z);\n"
    "            d = abs(p.y - y) / sqrt(1.0 + slope * slope) - half_t;\n"
    "        } else {\n"
    "            d = length(vec2(x - cx, p.y - y)) - half_t;\n"
    "        }\n"
    "        color = u_fill * clamp(0.5 - d, 0.0, 1.0);\n"
    "    }\n"
    "    float from = (end > t ? end + t : 0.0) + half_t, to = hs.x * 2.0 - half_t;\n"
    "    if (to >= from) {\n"
    "        float tx = clamp(x, from, to);\n"
    "        float d = length(vec2(x - tx, p.y)) - half_t;\n"
    "        color += u_border_color * clamp(0.5 - d, 0.0, 1.0) * (1.0 - color.a);\n"
    "    }\n"
    "    return color;\n"
    "}\n";

/* The wallpaper transitions, apart for C's string length limit. */
static const char fragment_transition1[] =
    "vec4 tnew(vec2 q) { return texture2D(u_texture, mix(u_new_uv.xy, u_new_uv.zw, q)); }\n"
    "vec4 told(vec2 q) { return texture2D(u_old, mix(u_old_uv.xy, u_old_uv.zw, q)); }\n"
    "vec4 tmap(vec2 q) { return texture2D(u_map, mix(u_new_uv.xy, u_new_uv.zw, q)); }\n"
    "float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
/* The subject: the map's, or without a map a blot in the middle. */
    "float tsubj(vec2 q, float mapped, vec2 size) {\n"
    "    if (mapped > 0.5) return tmap(q).b;\n"
    "    vec2 d = (q - 0.5) * vec2(size.x / max(size.y, 1.0), 1.0);\n"
    "    return 1.0 - smoothstep(0.18, 0.22, length(d) + (vnoise(q * 6.0) - 0.5) * 0.1);\n"
    "}\n"
/* 1 along the subject's edge, about w pixels wide. */
    "float toutline(vec2 q, vec2 size, float mapped, float w) {\n"
    "    vec2 dx = vec2(w / size.x, 0.0), dy = vec2(0.0, w / size.y);\n"
    "    float gx = tsubj(q + dx, mapped, size) - tsubj(q - dx, mapped, size);\n"
    "    float gy = tsubj(q + dy, mapped, size) - tsubj(q - dy, mapped, size);\n"
    "    return clamp(length(vec2(gx, gy)) * 1.6, 0.0, 1.0);\n"
    "}\n"
/* The new picture's lines: the map's edges, or found here. */
    "float tlines(vec2 q, vec2 size, float mapped) {\n"
    "    if (mapped > 0.5) return tmap(q).r;\n"
    "    vec2 dx = vec2(1.5 / size.x, 0.0), dy = vec2(0.0, 1.5 / size.y);\n"
    "    float gx = luma(tnew(q + dx).rgb - tnew(q - dx).rgb);\n"
    "    float gy = luma(tnew(q + dy).rgb - tnew(q - dy).rgb);\n"
    "    return smoothstep(0.06, 0.2, length(vec2(gx, gy)));\n"
    "}\n"
/* A first coat: the picture a little blurred, in a few flat tones. */
    "vec3 tcoat(vec2 q, vec2 size) {\n"
    "    vec2 o = 5.0 / size;\n"
    "    vec3 c = (tnew(q + vec2(o.x, o.y)).rgb + tnew(q - vec2(o.x, o.y)).rgb + tnew(q + vec2(o.x, -o.y)).rgb +\n"
    "              tnew(q - vec2(o.x, -o.y)).rgb) * 0.25;\n"
    "    float l = luma(c), lq = (floor(l * 4.0) + 0.5) / 4.0;\n"
    "    return clamp(c * (lq / max(l, 0.02)), 0.0, 1.0);\n"
    "}\n"
/* Dust: the new one's subject flashes white over the old, which goes dark;
   grains gather from the subject outward, white, then its colours, and
   settle into the picture. */
    "vec3 t_dust(vec2 f, vec2 size, float P, float mapped) {\n"
    "    vec3 od = told(f).rgb, nw = tnew(f).rgb;\n"
    "    float s = tsubj(f, mapped, size);\n"
    "    float g = mapped > 0.5 ? tmap(f).g : clamp(length(f - 0.5) * 1.3, 0.0, 1.0);\n"
    "    float flash = s * smoothstep(0.0, 0.07, P) * (1.0 - smoothstep(0.14, 0.3, P));\n"
    "    vec3 col = od * (1.0 - 0.93 * smoothstep(0.04, 0.3, P));\n"
    "    col = mix(col, vec3(0.96), flash * 0.9);\n"
    "    float lt = clamp((P - 0.16 - g * 0.5) / 0.4, 0.0, 1.0);\n"
    "    vec2 flow = (vec2(vnoise(f * 3.0 + 7.0), vnoise(f * 3.0 + 3.0)) - 0.5) * 2.0 + vec2(0.7, -0.3);\n"
    "    float far = (1.0 - lt) * (1.0 - lt);\n"
    "    vec2 sn = f + flow * far * 0.14;\n"
    "    float h = hash12(floor(sn * size / 2.0));\n"
    "    float on = step(h, lt * lt * 1.1) * step(0.001, lt);\n"
    "    vec3 grain = mix(vec3(0.85), tnew(sn).rgb * 1.2, smoothstep(0.12, 0.5, lt));\n"
    "    col = mix(col, grain, on);\n"
    "    return mix(col, nw, smoothstep(0.72, 1.0, lt));\n"
    "}\n";

static const char fragment_transition2[] =
/* Sketch: the subject's outline drawn in strokes over the old one; it
   fills black with its lineart in white, then is painted in patches, flat
   tones first; last the old one folds away into the distance behind it
   and the new background comes up. */
    "vec3 t_sketch(vec2 f, vec2 size, float P, float mapped) {\n"
    "    vec3 nw = tnew(f).rgb;\n"
    "    float s = tsubj(f, mapped, size);\n"
    "    float n = vnoise(f * 5.0);\n"
    "    float ol = toutline(f, size, mapped, 2.0);\n"
    "    float drawn = step(n, smoothstep(0.0, 0.2, P) * 1.15);\n"
    "    float inked = smoothstep(0.12, 0.26, P - n * 0.06);\n"
    "    float pn = vnoise(f * 9.0) * 0.6 + vnoise(f * 23.0) * 0.4;\n"
    "    float coat = smoothstep(0.0, 0.07, P - 0.3 - pn * 0.16);\n"
    "    float paint = smoothstep(0.0, 0.07, P - 0.44 - pn * 0.16);\n"
    "    float e = smoothstep(0.58, 1.0, P);\n"
    "    e = e * e;\n"
    "    vec2 aspect = vec2(size.x / max(size.y, 1.0), 1.0);\n"
    "    vec2 c = (f - 0.5) * aspect;\n"
    "    float a = 0.18 * e, ca = cos(a), sa = sin(a);\n"
    "    c = vec2(ca * c.x + sa * c.y, -sa * c.x + ca * c.y);\n"
    "    float sc = 1.0 - 0.9 * e, tilt = 0.9 * e;\n"
    "    float den = sc + tilt * c.y;\n"
    "    float sy = c.y / max(den, 1e-3);\n"
    "    float sx = c.x * (1.0 - tilt * sy) / sc;\n"
    "    vec2 sheet = vec2(sx, sy) / aspect + 0.5;\n"
    "    float inside = step(0.0, sheet.x) * step(sheet.x, 1.0) * step(0.0, sheet.y) * step(sheet.y, 1.0) * step(1e-3, den);\n"
    "    float up = smoothstep(0.0, 0.05, P - 0.6 - pn * 0.14);\n"
    "    vec3 col = mix(nw * mix(0.2, 1.0, up), told(sheet).rgb * (1.0 - 0.35 * e), inside);\n"
    "    vec3 sub = mix(vec3(0.02), vec3(0.95), tlines(f, size, mapped));\n"
    "    sub = mix(sub, tcoat(f, size), coat);\n"
    "    sub = mix(sub, nw, paint);\n"
    "    col = mix(col, sub, s * inked);\n"
    "    return mix(col, vec3(1.0), ol * drawn * (1.0 - paint));\n"
    "}\n"
/* Pencil: the subject's construction lines in blue over the old one; then
   a slanted sheet sweeps across from the right, pencil lines on paper at
   its front, flat paint behind, then the picture. */
    "vec3 t_pencil(vec2 f, vec2 size, float P, float mapped) {\n"
    "    vec3 od = told(f).rgb, nw = tnew(f).rgb;\n"
    "    float s = tsubj(f, mapped, size);\n"
    "    float ln = tlines(f, size, mapped);\n"
    "    float F = mix(1.06, -1.12, smoothstep(0.12, 0.97, P));\n"
    "    float dist = f.x - (1.0 - f.y) * 0.32 - F + (vnoise(f * vec2(3.0, 40.0)) - 0.5) * 0.03;\n"
    "    vec3 blue = vec3(0.36, 0.58, 0.95);\n"
    "    float pre = step(vnoise(f * 7.0 + 4.0), smoothstep(0.0, 0.2, P) * 1.2);\n"
    "    vec3 col = mix(od, blue, ln * s * pre * 0.9);\n"
    "    col *= 1.0 - 0.3 * exp(min(dist, 0.0) * 40.0) * step(dist, 0.0) * step(0.001, P);\n"
    "    vec3 paper = vec3(0.97, 0.955, 0.92);\n"
    "    vec3 sheet = mix(paper, mix(blue, vec3(0.16), s), ln * 0.95);\n"
    "    sheet *= 1.0 - 0.05 * step(dist, 0.035);\n"
    "    float pn = vnoise(f * 10.0) * 0.6 + vnoise(f * 26.0) * 0.4;\n"
    "    float lead = dist + s * 0.1;\n"
    "    float coat = smoothstep(0.0, 0.03, lead - 0.16 - pn * 0.14);\n"
    "    float paint = smoothstep(0.0, 0.03, lead - 0.36 - pn * 0.16);\n"
    "    vec3 painted = mix(sheet, mix(tcoat(f, size), vec3(0.15), ln * 0.35), coat);\n"
    "    painted = mix(painted, nw, paint);\n"
    "    return mix(col, painted, smoothstep(-0.002, 0.002, dist));\n"
    "}\n";

/* The simple transitions: short, from the pictures alone, no subject. Each
   eases its own progress. */
static const char fragment_simple1[] =
    "float tease(float x) { x = clamp(x, 0.0, 1.0); return x * x * (3.0 - 2.0 * x); }\n"
    "vec2 taspect(vec2 size) { return vec2(size.x / max(size.y, 1.0), 1.0); }\n"
    /* Past the edges, the picture mirrored rather than its last pixels smeared. */
    "vec2 tmirror(vec2 q) { return 1.0 - abs(1.0 - mod(q, 2.0)); }\n"
    "vec2 trot(vec2 c, float a) { float s = sin(a), k = cos(a); return vec2(k * c.x - s * c.y, s * c.x + k * c.y); }\n"
/* Fade: one into the other, both drifting in a little. */
    "vec3 s_fade(vec2 f, float P) {\n"
    "    float e = tease(P);\n"
    "    return mix(told(0.5 + (f - 0.5) / (1.0 + 0.04 * e)).rgb, tnew(0.5 + (f - 0.5) / (1.04 - 0.04 * e)).rgb, e);\n"
    "}\n"
/* Wipe: a slanted soft edge crosses from the left, shading the old one ahead of it. */
    "vec3 s_wipe(vec2 f, vec2 size, float P) {\n"
    "    float a = size.x / max(size.y, 1.0);\n"
    "    float x = f.x * a + (1.0 - f.y) * 0.3, soft = 0.05;\n"
    "    float edge = mix(-soft, a + 0.3 + soft, tease(P));\n"
    "    float m = 1.0 - smoothstep(edge - soft, edge + soft, x);\n"
    "    float shade = 1.0 - 0.4 * exp(-max(x - edge, 0.0) * 12.0) * smoothstep(0.0, 0.1, P);\n"
    "    return mix(told(f).rgb * shade, tnew(f).rgb, m);\n"
    "}\n"
/* Iris: a circle opens from the middle with a light rim, the new one settling inside it. */
    "vec3 s_iris(vec2 f, vec2 size, float P) {\n"
    "    vec2 a = taspect(size);\n"
    "    float d = length((f - 0.5) * a), e = tease(P);\n"
    "    float r = e * (length(0.5 * a) + 0.03), w = 1.5 / max(size.y, 1.0);\n"
    "    float m = 1.0 - smoothstep(r - w, r + w, d);\n"
    "    vec3 nw = tnew(0.5 + (f - 0.5) * (0.92 + 0.08 * e)).rgb;\n"
    "    float rim = exp(-(d - r) * (d - r) * 10000.0) * step(0.001, P) * (1.0 - e);\n"
    "    return mix(mix(told(f).rgb * (1.0 - 0.3 * e), nw, m), vec3(1.0), rim * 0.5);\n"
    "}\n"
/* Blinds: upright slats turn over one after another from the left. */
    "vec3 s_blinds(vec2 f, float P) {\n"
    "    float n = 9.0, i = floor(f.x * n), u = fract(f.x * n);\n"
    "    float t = tease((P - i / n * 0.4) / 0.6);\n"
    "    float w = abs(cos(t * 3.14159265));\n"
    "    float c = (u - 0.5) / max(w, 0.001);\n"
    "    vec2 q = vec2((i + 0.5 + c) / n, f.y);\n"
    "    vec3 col = mix(told(q).rgb, tnew(q).rgb, step(0.5, t)) * (0.5 + 0.5 * w);\n"
    "    return mix(vec3(0.02), col, step(abs(c), 0.5));\n"
    "}\n"
/* Pixels: the old one breaks into ever larger squares, and the new one
   comes back out of them. */
    "vec3 s_pixels(vec2 f, vec2 size, float P) {\n"
    "    float k = 1.0 - abs(2.0 * P - 1.0);\n"
    "    float cell = exp2(floor(k * 6.5)) * max(size.y / 1080.0, 0.5);\n"
    "    vec2 g = cell / size;\n"
    "    vec2 q = mix(f, (floor(f / g) + 0.5) * g, step(1.5, cell));\n"
    "    return mix(told(q).rgb, tnew(q).rgb, smoothstep(0.42, 0.58, P));\n"
    "}\n";

static const char fragment_simple2[] =
/* Shatter: the old one cracks into cells that shrink away, from the middle
   out and in no order, each edged in light as it goes. */
    "vec3 s_shatter(vec2 f, vec2 size, float P) {\n"
    "    vec2 a = taspect(size) * 7.0;\n"
    "    vec3 v = cells(f * a);\n"
    "    float delay = hash12(v.xy * 1.7) * 0.32 + length(v.xy / a - 0.5) * 0.36;\n"
    "    float t = clamp((P - delay) / 0.32, 0.0, 1.0);\n"
    "    float inset = mix(-0.05, 0.9, tease(t));\n"
    "    float keep = smoothstep(inset - 0.012, inset + 0.012, v.z) * step(t, 0.999);\n"
    "    vec3 col = mix(tnew(f).rgb, told(f).rgb * (1.0 - 0.35 * t), keep);\n"
    "    float edge = (1.0 - smoothstep(0.0, 0.025, abs(v.z - inset))) * step(0.001, t) * (1.0 - t);\n"
    "    return mix(col, vec3(1.0), edge * 0.6);\n"
    "}\n"
/* Burn: the old one burns away in noisy patches with a glowing edge. */
    "vec3 s_burn(vec2 f, vec2 size, float P) {\n"
    "    vec2 a = taspect(size);\n"
    "    float n = vnoise(f * a * 4.0) * 0.6 + vnoise(f * a * 11.0) * 0.3 + vnoise(f * a * 31.0) * 0.1;\n"
    "    float d = mix(-0.08, 1.08, P) - n;\n"
    "    float glow = exp(-abs(d) * 60.0) * step(0.001, P) * (1.0 - step(0.999, P));\n"
    "    vec3 col = mix(told(f).rgb, tnew(f).rgb, smoothstep(-0.004, 0.004, d));\n"
    "    return col + vec3(1.0, 0.55, 0.2) * glow * 0.9;\n"
    "}\n"
/* Swirl: the old one twists away around the middle, and the new one
   untwists into place. */
    "vec3 s_swirl(vec2 f, vec2 size, float P) {\n"
    "    vec2 a = taspect(size);\n"
    "    vec2 c = (f - 0.5) * a;\n"
    "    float e = tease(P), k = 1.0 - smoothstep(0.0, 0.9, length(c));\n"
    "    vec2 co = trot(c, e * 4.0 * k) / a + 0.5, cn = trot(c, -(1.0 - e) * 4.0 * k) / a + 0.5;\n"
    "    return mix(told(tmirror(co)).rgb, tnew(tmirror(cn)).rgb, smoothstep(0.3, 0.7, P));\n"
    "}\n"
/* Zoom: the old one rushes towards you, blurring, and the new one comes
   out of the blur. */
    "vec3 s_zoom(vec2 f, float P) {\n"
    "    float e = tease(P), m = smoothstep(0.35, 0.65, P);\n"
    "    float so = 1.0 + 0.5 * e * e, sn = 1.0 + 0.5 * (1.0 - e) * (1.0 - e);\n"
    "    float b = 0.1 * sin(3.14159265 * P);\n"
    "    vec3 acc = vec3(0.0);\n"
    "    for (int i = 0; i < 8; i++) {\n"
    "        vec2 d = (f - 0.5) * (1.0 - b * float(i) / 7.0);\n"
    "        acc += mix(told(0.5 + d / so).rgb, tnew(0.5 + d / sn).rgb, m);\n"
    "    }\n"
    "    return acc / 8.0;\n"
    "}\n";

static const char fragment_simple3[] =
/* Glitch: bands of the picture jump sideways with their colours split,
   flickering between the two until the new one holds. */
    "vec3 s_glitch(vec2 f, float P) {\n"
    "    float k = sin(3.14159265 * P), tick = floor(P * 24.0);\n"
    "    float band = floor(f.y * 18.0 + hash12(vec2(tick, 3.0)) * 5.0);\n"
    "    float h = hash12(vec2(band, tick));\n"
    "    vec2 q = vec2(f.x + (h - 0.5) * 0.12 * k * step(0.55, h), f.y);\n"
    "    float swap = step(hash12(vec2(band, 7.0)) * 0.4 + 0.3, P);\n"
    "    vec2 sp = vec2(0.012 * k, 0.0);\n"
    "    vec3 od = vec3(told(q + sp).r, told(q).g, told(q - sp).b);\n"
    "    vec3 nw = vec3(tnew(q + sp).r, tnew(q).g, tnew(q - sp).b);\n"
    "    return mix(od, nw, swap);\n"
    "}\n"
/* Tiles: square tiles flip over in no order. */
    "vec3 s_tiles(vec2 f, vec2 size, float P) {\n"
    "    vec2 a = taspect(size) * 8.0;\n"
    "    vec2 g = f * a, id = floor(g), u = fract(g);\n"
    "    float t = tease((P - hash12(id + 11.0) * 0.6) / 0.4);\n"
    "    float w = abs(cos(t * 3.14159265));\n"
    "    float c = (u.x - 0.5) / max(w, 0.001);\n"
    "    vec2 q = (id + vec2(0.5 + c, u.y)) / a;\n"
    "    vec3 col = mix(told(q).rgb, tnew(q).rgb, step(0.5, t)) * (0.55 + 0.45 * w);\n"
    "    return mix(vec3(0.02), col, step(abs(c), 0.5));\n"
    "}\n"
/* Ripple: a ring of waves spreads from the middle, the new one behind it. */
    "vec3 s_ripple(vec2 f, vec2 size, float P) {\n"
    "    vec2 a = taspect(size);\n"
    "    vec2 c = (f - 0.5) * a;\n"
    "    float r = length(c), e = tease(P);\n"
    "    float front = e * (length(0.5 * a) + 0.3), x = (r - front) / 0.12;\n"
    "    vec2 off = c / max(r, 1e-4) * sin((r - front) * 60.0) * exp(-x * x) * 0.02 * (1.0 - 0.7 * e) / a;\n"
    "    float m = 1.0 - smoothstep(front - 0.06, front + 0.06, r);\n"
    "    return mix(told(f + off).rgb, tnew(f + off).rgb, m);\n"
    "}\n"
/* Which simple one: 5 fade to 16 ripple. */
    "vec3 simple(vec2 f, vec2 size, float P, float kind) {\n"
    "    if (kind < 5.5) return s_fade(f, P);\n"
    "    if (kind < 6.5) return s_wipe(f, size, P);\n"
    "    if (kind < 7.5) return s_iris(f, size, P);\n"
    "    if (kind < 8.5) return s_blinds(f, P);\n"
    "    if (kind < 9.5) return s_pixels(f, size, P);\n"
    "    if (kind < 10.5) return s_shatter(f, size, P);\n"
    "    if (kind < 11.5) return s_burn(f, size, P);\n"
    "    if (kind < 12.5) return s_swirl(f, size, P);\n"
    "    if (kind < 13.5) return s_zoom(f, P);\n"
    "    if (kind < 14.5) return s_glitch(f, P);\n"
    "    if (kind < 15.5) return s_tiles(f, size, P);\n"
    "    return s_ripple(f, size, P);\n"
    "}\n";

/* The subject's second set and the paper ones (peel, origami). */
static const char fragment_subject_a1[] =
/* The subject's second set. u_focus: the subject's middle (x, y) and size
   (radius, in heights) where the map has one, else the middle; u_mapg:
   whether gather's grains read the map. */
    "uniform vec3 u_focus;\n"
    "uniform float u_mapg;\n"
    "vec4 tnewb(vec2 q, float b) { return texture2D(u_texture, mix(u_new_uv.xy, u_new_uv.zw, q), b); }\n"
    "vec4 toldb(vec2 q, float b) { return texture2D(u_old, mix(u_old_uv.xy, u_old_uv.zw, q), b); }\n"
    "vec3 tback(vec2 q) { return mix(told(q).rgb, vec3(0.94), 0.65); }\n"
/* The subject softened: the map's coarser level, or a softer blot. */
    "float ssoft(vec2 q, float mapped, vec2 size) {\n"
    "    if (mapped > 0.5) return texture2D(u_map, mix(u_new_uv.xy, u_new_uv.zw, q), 4.0).b;\n"
    "    vec2 d = (q - 0.5) * taspect(size);\n"
    "    return 1.0 - smoothstep(0.1, 0.34, length(d) + (vnoise(q * 6.0) - 0.5) * 0.1);\n"
    "}\n"
/* When each place comes in: the map's reveal time, the subject first, or
   outward from the middle. */
    "float sorder(vec2 q, float mapped, vec2 size) {\n"
    "    if (mapped > 0.5) return tmap(q).g;\n"
    "    return clamp(length((q - u_focus.xy) * taspect(size)) * 1.2, 0.0, 1.0);\n"
    "}\n"
    "float sreveal(vec2 q, float mapped, vec2 size, float r, float w) {\n"
    "    float g = sorder(q, mapped, size);\n"
    "    return smoothstep(g - w, g + w, r);\n"
    "}\n"
/* Lift: the new subject rises out first, small and high, its shadow on the
   old picture; it settles into place as its background grows in behind. */
    "vec3 t_lift(vec2 f, vec2 size, float P, float mapped) {\n"
    "    float e = smoothstep(0.02, 0.5, P);\n"
    "    vec2 c = u_focus.xy;\n"
    "    vec2 q = (f - c) / mix(0.8, 1.0, e) + c + vec2(0.0, 0.06 * (1.0 - e));\n"
    "    float inq = step(0.0, q.x) * step(q.x, 1.0) * step(0.0, q.y) * step(q.y, 1.0);\n"
    "    float s = tsubj(q, mapped, size) * inq * smoothstep(0.0, 0.1, P);\n"
    "    vec2 so = vec2(0.01, 0.022) * (1.0 + 2.5 * (1.0 - e));\n"
    "    float sh = ssoft(q - so, mapped, size) * inq;\n"
    "    vec3 od = told((f - 0.5) * mix(1.0, 0.96, e) + 0.5).rgb * (1.0 - 0.5 * smoothstep(0.0, 0.4, P));\n"
    "    vec3 bg = mix(od, tnew(f).rgb, sreveal(f, mapped, size, (P - 0.5) / 0.45, 0.08));\n"
    "    bg *= 1.0 - 0.55 * sh * smoothstep(0.0, 0.15, P) * (1.0 - smoothstep(0.75, 1.0, P));\n"
    "    return mix(bg, tnew(q).rgb * (1.0 + 0.08 * (1.0 - e)), s);\n"
    "}\n"
/* Watercolour: the old one washes out to paper; the new one bleeds in from
   the subject, its edges pooled darker, the paper's grain in it. */
    "vec3 t_water(vec2 f, vec2 size, float P, float mapped) {\n"
    "    float n = vnoise(f * 5.0) * 0.6 + vnoise(f * 13.0) * 0.4;\n"
    "    float t = sorder(f, mapped, size) * 0.7 + n * 0.3;\n"
    "    float r = (P - 0.12) / 0.78 * 1.05;\n"
    "    float wet = smoothstep(t - 0.07, t, r);\n"
    "    float edge = exp(-pow((r - t + 0.012) / 0.018, 2.0)) * step(0.0, r);\n"
    "    float grain = vnoise(f * size / 3.0);\n"
    "    vec3 paper = vec3(0.95, 0.93, 0.89) * (0.95 + 0.05 * grain);\n"
    "    vec3 od = mix(told(f).rgb, paper, 0.8 * smoothstep(0.0, 0.3, P));\n"
    "    vec2 bleed = (vec2(vnoise(f * 8.0 + 3.0), vnoise(f * 8.0 + 9.0)) - 0.5) * 0.012 * (1.0 - smoothstep(0.6, 1.0, P));\n"
    "    vec3 paint = mix(paper, tnewb(f + bleed, 1.5).rgb, 0.85 + 0.15 * smoothstep(0.5, 1.0, P)) * (0.9 + 0.1 * grain);\n"
    "    vec3 col = mix(od, paint, wet) * (1.0 - 0.35 * edge * (1.0 - smoothstep(0.85, 1.0, P)));\n"
    "    return mix(col, tnew(f).rgb, smoothstep(0.82, 1.0, P));\n"
    "}\n";

static const char fragment_subject_a2[] =
/* Focus pull: the old one goes soft; the new one comes in soft, its subject
   sharpens first over a background of bokeh, then the background does. */
    "vec3 bokeh(vec2 f, vec2 size, float amount) {\n"
    "    vec2 a = taspect(size) * 12.0;\n"
    "    vec3 c = cells(f * a);\n"
    "    vec3 col = tnewb(c.xy / a, 5.0).rgb;\n"
    "    return col * smoothstep(0.34, 0.26, length(f * a - c.xy)) * smoothstep(0.55, 0.85, luma(col)) * amount;\n"
    "}\n"
    "vec3 t_focus(vec2 f, vec2 size, float P, float mapped) {\n"
    "    float swap = smoothstep(0.22, 0.42, P);\n"
    "    float s = tsubj(f, mapped, size);\n"
    "    float bgsharp = smoothstep(0.7, 0.98, P);\n"
    "    float b = mix(5.0, 0.0, mix(bgsharp, smoothstep(0.38, 0.62, P), s));\n"
    "    vec3 col = mix(toldb(f, 5.0 * smoothstep(0.0, 0.3, P)).rgb, tnewb(f, b).rgb, swap);\n"
    "    return col + bokeh(f, size, 0.5 * swap * (1.0 - s) * (1.0 - bgsharp));\n"
    "}\n";

static const char fragment_subject_b1[] =
/* Spotlight: the stage goes dark; a beam sweeps in and settles on the new
   subject, lit warm in it; then the lights come up. */
    "vec3 t_spot(vec2 f, vec2 size, float P, float mapped) {\n"
    "    vec2 a = taspect(size);\n"
    "    float k = smoothstep(0.1, 0.55, P);\n"
    "    vec2 from = vec2(-0.25, 0.2), via = vec2(0.75, -0.1);\n"
    "    vec2 at = mix(mix(from, via, k), mix(via, u_focus.xy, k), k);\n"
    "    at += vec2(sin(P * 17.0), cos(P * 13.0)) * 0.015 * (1.0 - k);\n"
    "    float settle = smoothstep(0.5, 0.62, P);\n"
    "    float up = smoothstep(0.7, 1.0, P);\n"
    "    float R = mix(0.16, max(u_focus.z * 1.35, 0.17), settle) + up * 1.6;\n"
    "    float beam = smoothstep(R, R * 0.8, length((f - at) * a));\n"
    "    vec3 scene = mix(told(f).rgb, tnew(f).rgb, settle);\n"
    "    float ambient = mix(1.0, 0.1, smoothstep(0.0, 0.18, P) * (1.0 - up));\n"
    "    float light = max(ambient, beam * mix(1.0, 1.15, 1.0 - up));\n"
    "    vec3 col = scene * light * mix(vec3(1.0), vec3(1.08, 1.0, 0.9), beam * (1.0 - up));\n"
    "    col += vec3(0.04) * beam * (1.0 - up) * hash12(floor(f * size / 2.0) + floor(P * 30.0));\n"
    "    return col * (1.0 + 0.18 * tsubj(f, mapped, size) * settle * (1.0 - up) * beam);\n"
    "}\n"
/* Silhouette: the subject black over the old one, backlit, a glow round its
   outline; colour fills it from inside, then the background dawns. */
    "vec3 t_silh(vec2 f, vec2 size, float P, float mapped) {\n"
    "    float s = tsubj(f, mapped, size);\n"
    "    float soft = ssoft(f, mapped, size);\n"
    "    float appear = smoothstep(0.02, 0.22, P);\n"
    "    float fill = smoothstep(0.3, 0.62, P);\n"
    "    float dawn = smoothstep(0.58, 1.0, P);\n"
    "    vec3 od = told(f).rgb * (1.0 - 0.45 * appear);\n"
    "    vec3 bg = mix(od, tnew(f).rgb, sreveal(f, mapped, size, (P - 0.6) / 0.38, 0.1));\n"
    "    vec3 glow = vec3(1.0, 0.86, 0.62);\n"
    "    bg += glow * clamp(soft * 1.6 - s, 0.0, 1.0) * appear * (1.0 - dawn) * 0.9;\n"
    "    float inner = smoothstep(1.0 - fill * 1.1, 1.05 - fill * 1.1, soft);\n"
    "    vec3 sub = mix(vec3(0.015), tnew(f).rgb, inner);\n"
    "    sub += glow * toutline(f, size, mapped, 1.5) * 0.6 * appear * (1.0 - fill);\n"
    "    return mix(bg, sub, s * appear);\n"
    "}\n"
/* Neon: the old one goes dark; the subject's outline flickers on as a
   glowing tube, buzzes once, then the subject fills and the rest lights up. */
    "vec3 t_neon(vec2 f, vec2 size, float P, float mapped) {\n"
    "    float lit = smoothstep(0.62, 1.0, P);\n"
    "    float on = P < 0.18 ? 0.0 : P < 0.32 ? step(0.45, hash12(vec2(floor(P * 45.0), 3.0))) : 1.0;\n"
    "    on *= 1.0 - 0.7 * step(0.46, P) * step(P, 0.49);\n"
    "    vec3 c = tnewb(f, 2.0).rgb;\n"
    "    vec3 tube = mix(c / max(max(c.r, c.g), max(c.b, 0.08)), vec3(1.0, 0.3, 0.75), 0.35);\n"
    "    float core = toutline(f, size, mapped, 1.2);\n"
    "    float glow = toutline(f, size, mapped, 7.0);\n"
    "    vec3 od = told(f).rgb * (1.0 - 0.8 * smoothstep(0.0, 0.2, P));\n"
    "    float fill = smoothstep(0.5, 0.7, P - (1.0 - f.y) * 0.08) * tsubj(f, mapped, size);\n"
    "    vec3 col = mix(od, tnew(f).rgb, max(fill, sreveal(f, mapped, size, (P - 0.62) / 0.36, 0.1)));\n"
    "    float neon = on * (1.0 - lit);\n"
    "    return col + tube * glow * 0.55 * neon + mix(tube, vec3(1.0), 0.6) * core * neon;\n"
    "}\n";

static const char fragment_subject_b2[] =
/* Hologram: the old one dims blue; the subject is projected in, scan-lined
   and flickering, built from the bottom up; it turns solid, then the rest. */
    "vec3 t_holo(vec2 f, vec2 size, float P, float mapped) {\n"
    "    float build = smoothstep(0.12, 0.5, P);\n"
    "    float solid = smoothstep(0.52, 0.75, P);\n"
    "    float band = floor(f.y * 40.0);\n"
    "    float jit = (hash12(vec2(band, floor(P * 24.0))) - 0.5) * 0.03 * step(0.85, hash12(vec2(band * 0.3, floor(P * 9.0))));\n"
    "    vec2 q = f + vec2(jit * (1.0 - solid), 0.0);\n"
    "    float s = tsubj(q, mapped, size) * step(1.0 - f.y, build * 1.1);\n"
    "    vec3 nw = tnew(q).rgb;\n"
    "    vec3 holo = vec3(0.25, 0.85, 1.0) * (luma(nw) * 1.3 + 0.15);\n"
    "    holo *= (0.8 + 0.2 * sin(f.y * size.y * 1.4)) * (0.75 + 0.25 * hash12(vec2(floor(P * 30.0), 1.0)));\n"
    "    float sweep = exp(-pow((1.0 - f.y - build * 1.1) / 0.01, 2.0)) * (1.0 - solid);\n"
    "    vec3 od = told(f).rgb * mix(vec3(1.0), vec3(0.35, 0.45, 0.6), smoothstep(0.0, 0.22, P));\n"
    "    vec3 bg = mix(od, tnew(f).rgb, sreveal(f, mapped, size, (P - 0.7) / 0.28, 0.1));\n"
    "    vec3 col = mix(bg, mix(bg + holo * 0.85, nw, solid), s);\n"
    "    return col + vec3(0.3, 0.9, 1.0) * sweep * tsubj(f, mapped, size) * 0.8;\n"
    "}\n";

static const char fragment_subject_c1[] =
/* Halftone: the new one printed in big CMYK dots with an ink outline, the
   subject first; the dots shrink into the picture. */
    "float hdot(vec2 p, float ang, float cell, float amount) {\n"
    "    float c = cos(ang), s = sin(ang);\n"
    "    vec2 r = vec2(c * p.x + s * p.y, -s * p.x + c * p.y) / cell;\n"
    "    float rad = sqrt(clamp(amount, 0.0, 1.0)) * 0.7;\n"
    "    return smoothstep(rad + 0.06, rad - 0.06, length(fract(r) - 0.5));\n"
    "}\n"
    "vec3 t_halftone(vec2 f, vec2 size, float P, float mapped) {\n"
    "    vec3 nw = tnew(f).rgb;\n"
    "    float k = 1.0 - max(nw.r, max(nw.g, nw.b));\n"
    "    vec3 cmy = (1.0 - nw - k) / max(1.0 - k, 0.001);\n"
    "    float cell = mix(16.0, 2.0, smoothstep(0.45, 0.85, P));\n"
    "    vec2 p = f * size;\n"
    "    vec3 ink = vec3(0.97, 0.95, 0.9);\n"
    "    ink *= 1.0 - vec3(0.9, 0.0, 0.0) * hdot(p, 0.26, cell, cmy.x);\n"
    "    ink *= 1.0 - vec3(0.0, 0.9, 0.0) * hdot(p, 1.31, cell, cmy.y);\n"
    "    ink *= 1.0 - vec3(0.0, 0.0, 0.9) * hdot(p, 0.0, cell, cmy.z);\n"
    "    ink *= 1.0 - 0.9 * hdot(p, 0.79, cell, k);\n"
    "    ink = mix(ink, vec3(0.05), tlines(f, size, mapped) * 0.8 * (1.0 - smoothstep(0.6, 0.9, P)));\n"
    "    vec3 od = told(f).rgb * (1.0 - 0.3 * smoothstep(0.0, 0.3, P));\n"
    "    vec3 col = mix(od, ink, sreveal(f, mapped, size, (P - 0.05) / 0.5, 0.04));\n"
    "    return mix(col, nw, smoothstep(0.78, 1.0, P));\n"
    "}\n"
/* Stained glass: the new one set in coloured glass cells with lead between,
   the subject's first, a sheen of light across; then the picture through it. */
    "vec3 t_glass(vec2 f, vec2 size, float P, float mapped) {\n"
    "    vec2 a = taspect(size) * 16.0;\n"
    "    vec3 c = cells(f * a);\n"
    "    vec2 cf = c.xy / a;\n"
    "    float t = sorder(clamp(cf, 0.0, 1.0), mapped, size) * 0.75 + hash12(c.xy) * 0.25;\n"
    "    float placed = step(t, (P - 0.04) / 0.55);\n"
    "    vec3 nw = tnew(f).rgb, pane = tnewb(clamp(cf, 0.0, 1.0), 3.0).rgb;\n"
    "    pane = mix(vec3(luma(pane)), pane, 1.5);\n"
    "    float sheen = exp(-pow((f.x + f.y * 0.6 - mix(-0.3, 1.9, smoothstep(0.45, 0.8, P))) / 0.08, 2.0));\n"
    "    vec3 glass = pane * (1.1 + 0.2 * vnoise(f * 40.0)) + sheen * 0.35;\n"
    "    glass = mix(glass, nw * 1.05, smoothstep(0.62, 0.88, P));\n"
    "    glass = mix(glass, vec3(0.08), (1.0 - smoothstep(0.03, 0.07, c.z)) * (1.0 - smoothstep(0.82, 1.0, P)));\n"
    "    vec3 od = told(f).rgb * (1.0 - 0.5 * smoothstep(0.0, 0.3, P));\n"
    "    return mix(od, mix(glass, nw, smoothstep(0.9, 1.0, P)), placed);\n"
    "}\n";

static const char fragment_subject_c2[] =
/* Shadow first: the new subject's shadow sweeps in long across the old one
   and settles; the subject comes up out of it; then the background. */
    "vec3 t_shadow(vec2 f, vec2 size, float P, float mapped) {\n"
    "    float a = smoothstep(0.0, 0.42, P);\n"
    "    vec2 c = u_focus.xy;\n"
    "    vec2 q = c + (f - c) * vec2(1.0, mix(0.55, 1.0, a)) + vec2(-0.02, -0.03) + vec2(-0.25, -0.12) * (1.0 - a);\n"
    "    float sh = ssoft(q, mapped, size) * smoothstep(0.0, 0.2, P);\n"
    "    vec3 bg = mix(told(f).rgb, tnew(f).rgb, sreveal(f, mapped, size, (P - 0.6) / 0.38, 0.1));\n"
    "    bg *= 1.0 - 0.6 * sh * (1.0 - smoothstep(0.85, 1.0, P));\n"
    "    vec3 sub = tnew(f).rgb * mix(0.1, 1.0, smoothstep(0.45, 0.7, P));\n"
    "    return mix(bg, sub, tsubj(f, mapped, size) * smoothstep(0.38, 0.62, P));\n"
    "}\n"
    "vec3 subject2(vec2 f, vec2 size, float P, float kind, float mapped) {\n"
    "    if (kind < 26.5) return t_lift(f, size, P, mapped);\n"
    "    if (kind < 27.5) return t_water(f, size, P, mapped);\n"
    "    if (kind < 28.5) return t_focus(f, size, P, mapped);\n"
    "    if (kind < 29.5) return t_spot(f, size, P, mapped);\n"
    "    if (kind < 30.5) return t_silh(f, size, P, mapped);\n"
    "    if (kind < 31.5) return t_neon(f, size, P, mapped);\n"
    "    if (kind < 32.5) return t_holo(f, size, P, mapped);\n"
    "    if (kind < 33.5) return t_halftone(f, size, P, mapped);\n"
    "    if (kind < 34.5) return t_glass(f, size, P, mapped);\n"
    "    return t_shadow(f, size, P, mapped);\n"
    "}\n";

static const char fragment_paper1[] =
/* Peel: the old one peels off from the bottom right corner like a sticker,
   curling round a roll whose underside shows the back of the paper, a
   shadow on the new one beside it. */
    "bool tinside(vec2 q) { return q.x >= 0.0 && q.y >= 0.0 && q.x <= 1.0 && q.y <= 1.0; }\n"
    "vec3 t_peel(vec2 f, vec2 size, float P) {\n"
    "    vec2 a = taspect(size);\n"
    "    vec2 p = f * a, dir = normalize(a);\n"
    "    float R = 0.1, PI = 3.14159265;\n"
    "    float L = mix(dot(a, dir) + 0.02, -PI * R * 0.5 - 0.06, tease(P));\n"
    "    float d = dot(p, dir) - L;\n"
    "    if (d > R) return tnew(f).rgb * (1.0 - 0.45 * exp(-(d - R) / 0.06));\n"
    "    if (d >= 0.0) {\n"
    "        float th = asin(clamp(d / R, 0.0, 1.0));\n"
    "        vec2 back = (p + dir * (R * (PI - th) - d)) / a;\n"
    "        vec2 front = (p + dir * (R * th - d)) / a;\n"
    "        if (tinside(back)) return tback(back) * (0.7 + 0.3 * cos(th));\n"
    "        if (tinside(front)) return told(front).rgb * (0.55 + 0.45 * cos(th));\n"
    "        return tnew(f).rgb * 0.6;\n"
    "    }\n"
    "    vec2 back = (p + dir * (PI * R - 2.0 * d)) / a;\n"
    "    if (tinside(back)) return tback(back) * 0.95;\n"
    "    return told(f).rgb * (1.0 - 0.3 * exp(d / 0.04));\n"
    "}\n"
/* Origami: the old one folds its right half over onto its left, then the
   top over the bottom, then the folded square flies off; the new one under.
   A flap turning about an axis by th, lifting toward you: the place along
   it (0 at the axis) seen at offset x from the axis, and how much nearer. */
    "vec2 tflap(float x, float th) {\n"
    "    float u = x / (cos(th) - 0.8 * x * sin(th));\n"
    "    return vec2(u, 1.0 + 0.8 * u * sin(th));\n"
    "}\n"
    "vec3 t_origami(vec2 f, vec2 size, float P) {\n"
    "    float e1 = tease(P / 0.36), e2 = tease((P - 0.36) / 0.32), e3 = tease((P - 0.68) / 0.32);\n"
    "    float PI = 3.14159265;\n"
    "    vec3 nw = tnew(f).rgb;\n"
    "    if (e3 > 0.0) { // The folded quarter flying off, smaller, turning.\n"
    "        vec2 at = mix(vec2(0.25, 0.75), vec2(1.25, -0.3), e3);\n"
    "        float sc = 1.0 - 0.85 * e3;\n"
    "        vec2 g = trot(f - at, -1.2 * e3) / max(sc, 0.01) + vec2(0.25, 0.75);\n"
    "        if (g.x >= 0.0 && g.x <= 0.5 && g.y >= 0.5 && g.y <= 1.0) return tback(vec2(g.x, 1.0 - g.y)) * (0.9 - 0.2 * e3);\n"
    "        return nw;\n"
    "    }\n"
    "    if (e2 > 0.0) { // The left half's top folding down over its bottom.\n"
    "        float th = PI * e2;\n"
    "        vec2 fl = tflap(0.5 - f.y, th);\n"
    "        float x = 0.25 + (f.x - 0.25) * fl.y;\n"
    "        if (fl.x >= 0.0 && fl.x <= 0.5 && x >= 0.0 && x <= 0.5)\n"
    "            return (cos(th) > 0.0 ? tback(vec2(1.0 - x, 0.5 - fl.x)) : tback(vec2(x, 0.5 - fl.x))) * (0.65 + 0.35 * abs(cos(th)));\n"
    "        if (f.x <= 0.5 && f.y >= 0.5) return tback(vec2(1.0 - f.x, f.y));\n"
    "        return nw * (f.x < 0.55 ? 0.8 : 1.0);\n"
    "    }\n"
    "    float th = PI * e1; // The right half folding over onto the left.\n"
    "    vec2 fl = tflap(f.x - 0.5, th);\n"
    "    float y = 0.5 + (f.y - 0.5) * fl.y;\n"
    "    if (fl.x >= 0.0 && fl.x <= 0.5 && y >= 0.0 && y <= 1.0)\n"
    "        return (cos(th) > 0.0 ? told(vec2(0.5 + fl.x, y)).rgb : tback(vec2(0.5 + fl.x, y))) * (0.6 + 0.4 * abs(cos(th)));\n"
    "    if (f.x < 0.5) return told(f).rgb;\n"
    "    return nw * mix(0.6, 1.0, e1);\n"
    "}\n";

/* Sand: the picture as grains, one for each cell of a grid over it (u_grid
   cells across and down). The same timing in the grains' program and in
   the transition's base, which shows each cell's old colour until its grain
   leaves and its new one once it has landed. 17 vortex, 18 globe, 19
   galaxy, 20 tornado: each grain lifts off with the old colour, flies into
   the shape, turns the new colour there and lands. 21 bloom, 22 drift: the
   old picture's grains fly away and the new one's fly in. */
static const char sand_common[] =
    "float sand_rim(vec2 uv) {\n"
    "    vec2 dc = uv - 0.5;\n"
    "    float box = clamp(max(abs(dc.x), abs(dc.y)) * 2.0, 0.0, 1.0);\n"
    "    float round_ = clamp(length(dc) * 1.4142136, 0.0, 1.0);\n"
    "    return pow(mix(box, round_, 0.25), 1.5);\n"
    "}\n"
    /* A shape's grain: where it is in its flight, <= 0 home, >= 1 landed;
       the middle first. */
    "float sand_local(vec2 uv, float h, float P) {\n"
    "    return (P - (sand_rim(uv) * 0.8 + h * 0.2) * 0.6) / 0.4;\n"
    "}\n"
    /* Bloom's and drift's: the old grain's flight (role 0), the edges
       first, and the new one's (role 1), the middle first; drift's from
       the left. */
    "float sand_flight(vec2 uv, float h, float P, float kind, float role) {\n"
    "    float rim = sand_rim(uv);\n"
    "    float dep = kind > 21.5 ? uv.x : role > 0.5 ? rim : 1.0 - rim;\n"
    "    if (role > 0.5) return clamp(((P - 0.08) / 0.66 - 0.04) * 2.3 - dep * 0.65 - h * 0.2, 0.0, 1.0);\n"
    "    return clamp(P / 0.55 * 1.9 - dep * 0.65 - h * 0.2, 0.0, 1.0);\n"
    "}\n"
    "float sand_hash(vec2 cell, float role) { return hash12(cell + (role > 0.5 ? 19.0 : 7.0)); }\n"
    /* Hourglass (23): the old grains fall from the top down, the new ones
       land from the bottom up. Gather (24): both in the order g, the map's
       reveal time, the subject first. */
    "float sand_leave(vec2 uv, float h, float kind, float g) {\n"
    "    if (kind < 23.5) return uv.y * 0.35 + h * 0.06;\n"
    "    return 0.03 + g * 0.4 + h * 0.05;\n"
    "}\n"
    "float sand_land(vec2 uv, float h, float kind, float g) {\n"
    "    if (kind < 23.5) return 0.4 + (1.0 - uv.y) * 0.48 + h * 0.06;\n"
    "    return 0.32 + g * 0.55 + h * 0.06;\n"
    "}\n";

/* The base under the grains. */
static const char fragment_sand[] =
    "uniform vec2 u_grid;\n"
    "vec3 t_sand(vec2 f, float P, float kind) {\n"
    "    vec2 cell = floor(clamp(f, 0.0, 0.9999) * u_grid);\n"
    "    vec2 uv = (cell + 0.5) / u_grid;\n"
    "    vec3 od = told(f).rgb, nw = tnew(f).rgb;\n"
    "    vec3 ghost = mix(od, nw, smoothstep(0.3, 0.8, P)) * 0.08;\n"
    "    if (kind > 24.5) return nw * mix(0.55, 1.0, smoothstep(0.3, 1.0, P));\n" /* Shards: the new one under them. */
    "    if (kind > 22.5) {\n"
    "        float g = 0.0;\n"
    "        if (kind > 23.5) g = u_mapg > 0.5 ? texture2D(u_map, mix(u_new_uv.xy, u_new_uv.zw, uv), -8.0).g\n"
    "                                         : clamp(length((uv - u_focus.xy) * vec2(u_rect.z / max(u_rect.w, 1.0), 1.0)) * 1.2, 0.0, 1.0);\n"
    "        if (P < sand_leave(uv, sand_hash(cell, 0.0), kind, g)) return od;\n"
    "        return P >= sand_land(uv, sand_hash(cell, 1.0), kind, g) ? nw : ghost;\n"
    "    }\n"
    "    if (kind < 20.5) {\n"
    "        float l = sand_local(uv, sand_hash(cell, 0.0), P);\n"
    "        return l <= 0.0 ? od : l >= 1.0 ? nw : ghost;\n"
    "    }\n"
    "    if (sand_flight(uv, sand_hash(cell, 0.0), P, kind, 0.0) <= 0.0) return od;\n"
    "    if (sand_flight(uv, sand_hash(cell, 1.0), P, kind, 1.0) >= 1.0) return nw;\n"
    "    return ghost;\n"
    "}\n";

/* The grains' program: a point each, a_id its number (those from u_count
   on are bloom's and drift's new ones). */
static const char sand_vertex_head[] =
    "attribute float a_id;\n"
    "uniform vec2 u_grid;\n"
    "uniform float u_count;\n"
    "uniform vec4 u_rect;\n"   /* The picture, in buffer pixels before the transform. */
    "uniform vec2 u_view;\n"
    "uniform vec3 u_mx;\n"
    "uniform vec3 u_my;\n"
    "uniform vec3 u_mw;\n"
    "uniform float u_progress;\n"
    "uniform float u_kind;\n"
    "uniform float u_grain;\n" /* A cell's size in buffer pixels. */
    "uniform vec4 u_new_uv;\n"
    "uniform vec4 u_old_uv;\n"
    "uniform vec3 u_focus;\n"
    "uniform float u_mapg;\n"
    "#ifdef SAND_MAP\n"
    "uniform sampler2D u_map;\n"
    "#endif\n"
    "varying vec2 v_new;\n"
    "varying vec2 v_old;\n"
    "varying vec2 v_pos;\n"
    "varying float v_mix;\n"
    "varying float v_alpha;\n"
    "varying float v_bright;\n"
    "varying vec3 v_bary;\n"  /* Shards: where in the triangle, for the cracks. */
    "varying float v_crack;\n";

/* Where a shape's grain flies to. */
static const char sand_vertex_shapes[] =
    "vec2 sand_shape(vec2 uv, vec2 C, vec2 S, float h2, float h3, float l, out float depth) {\n"
    "    float TAU = 6.2831853, s = min(S.x, S.y), P = u_progress;\n"
    "    vec2 dc = uv - 0.5;\n"
    "    float spin = P * TAU * 1.3;\n"
    "    if (u_kind < 17.5) {\n" /* Vortex: a tilted ring, turning. */
    "        float a = atan(dc.y, dc.x) + spin * 1.2;\n"
    "        float rr = s * (0.3 + h3 * 0.12);\n"
    "        depth = sin(a) * 0.5 + 0.5;\n"
    "        return C + vec2(cos(a) * rr, sin(a) * rr * 0.42 + (h2 - 0.5) * s * 0.07);\n"
    "    }\n"
    "    if (u_kind < 18.5) {\n" /* Globe: the picture wrapped round a sphere, turning. */
    "        float lon = uv.x * TAU + spin, lat = (uv.y - 0.5) * 3.14159265;\n"
    "        float shell = s * 0.42 * (1.0 + (h2 - 0.5) * 0.15);\n"
    "        depth = cos(lat) * cos(lon) * 0.5 + 0.5;\n"
    "        return C + vec2(cos(lat) * sin(lon), sin(lat)) * shell;\n"
    "    }\n"
    "    if (u_kind < 19.5) {\n" /* Galaxy: a flat disc, faster near the middle. */
    "        float rad = clamp(length(dc) * 2.0, 0.0, 1.0);\n"
    "        float a = atan(dc.y, dc.x) + P * TAU * (0.4 + 1.3 * (1.0 - rad));\n"
    "        float R = s * 0.55;\n"
    "        depth = 0.65 + 0.35 * (sin(a) * 0.5 + 0.5);\n"
    "        return C + vec2(cos(a) * rad * R * 1.3, sin(a) * rad * R * 0.4 + (h2 - 0.5) * s * 0.07);\n"
    "    }\n"
    /* Tornado: a funnel, wide at the top, turning faster low down. */
    "    float t = 1.0 - uv.y;\n"
    "    float rr = s * 0.44 * mix(0.12, 1.0, t) * (1.0 + (h2 - 0.5) * 0.2);\n"
    "    float a = uv.x * TAU + P * TAU * (1.4 + (1.0 - t) * 2.2) + h3 * 0.3;\n"
    "    float sway = sin(t * 3.14159265 * 1.2 + l * TAU * 0.6) * S.x * 0.05;\n"
    "    depth = sin(a) * 0.5 + 0.5;\n"
    "    return vec2(C.x + rr * cos(a) + sway, C.y - (t - 0.5) * S.y * 0.86 + sin(a) * rr * 0.12);\n"
    "}\n";

static const char sand_vertex_more1[] =
/* Hourglass and gather, the two pictures' grains; shards, triangles. */
    "void hide() { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); gl_PointSize = 1.0; v_alpha = 0.0; }\n"
/* Gather's order: the map's reveal time where the grains can read it. */
    "float sand_gorder_v(vec2 uv, vec2 S) {\n"
    "#ifdef SAND_MAP\n"
    "    if (u_mapg > 0.5) return texture2DLod(u_map, mix(u_new_uv.xy, u_new_uv.zw, uv), 0.0).g;\n"
    "#endif\n"
    "    return clamp(length((uv - u_focus.xy) * vec2(S.x / S.y, 1.0)) * 1.2, 0.0, 1.0);\n"
    "}\n"
/* A grain of hourglass or gather: false when it isn't drawn. */
    "bool sand_pour(vec2 uv, vec2 S, vec2 H, float role, float h, float h2, float h3,\n"
    "               out vec2 p, out float alpha, out float bright) {\n"
    "    float TAU = 6.2831853, P = u_progress;\n"
    "    float g = u_kind > 23.5 ? sand_gorder_v(uv, S) : 0.0;\n"
    "    float G = 16.0 * S.y;\n"
    "    alpha = 1.0;\n"
    "    bright = 1.0 + 0.2 * h2;\n"
    "    if (role < 0.5) {\n"
    "        float t = P - sand_leave(uv, h, u_kind, g);\n"
    "        if (t <= 0.0) return false;\n"
    "        if (u_kind < 23.5) { // Falling from where it was.\n"
    "            p = H + vec2((h2 - 0.5) * S.x * 0.06 * t + sin(t * 20.0 + h * TAU) * 2.0, 0.5 * G * t * t);\n"
    "            return p.y < u_rect.y + S.y + u_grain;\n"
    "        }\n"
    "        float k = t / 0.3; // Blowing away from the subject, up, fading.\n"
    "        if (k >= 1.0) return false;\n"
    "        vec2 out_ = normalize((uv - u_focus.xy) * vec2(S.x / S.y, 1.0) + vec2(1e-3));\n"
    "        p = H + (out_ * S.y * 0.25 + vec2(0.0, -S.y * 0.15)) * k * k\n"
    "            + vec2(sin(k * 9.0 + h * TAU), cos(k * 7.0 + h2 * TAU)) * S.y * 0.02 * k;\n"
    "        alpha = 1.0 - k;\n"
    "        return true;\n"
    "    }\n"
    "    float t = sand_land(uv, h, u_kind, g) - P;\n"
    "    if (t <= 0.0 || t > 0.45) return false;\n"
    "    if (u_kind < 23.5) { // Falling into place from above, the bottom first.\n"
    "        p = H + vec2((h2 - 0.5) * S.x * 0.03 * t, -0.5 * G * t * t);\n"
    "        return p.y > u_rect.y - u_grain;\n"
    "    }\n"
    "    float k = t / 0.3; // Spiralling in to its place, sparkling as it lands.\n"
    "    if (k >= 1.0) return false;\n"
    "    float ang = k * k * TAU * 1.2 + h * TAU;\n"
    "    p = H + vec2(cos(ang), sin(ang)) * S.y * 0.45 * k * k * (0.6 + h2 * 0.6) + vec2(0.0, -S.y * 0.1 * k);\n"
    "    alpha = smoothstep(1.0, 0.75, k);\n"
    "    bright = 1.0 + 0.7 * (1.0 - k) * step(0.85, h3);\n"
    "    return true;\n"
    "}\n";

static const char sand_vertex_more2[] =
/* A corner of shards' grid, those inside moved a little. */
    "vec2 shard_corner(vec2 v) {\n"
    "    if (v.x > 0.5 && v.y > 0.5 && v.x < u_grid.x - 0.5 && v.y < u_grid.y - 0.5) v += (hash22(v) - 0.5) * 0.7;\n"
    "    return v / u_grid;\n"
    "}\n"
/* Shards: the old picture as triangles; cracks run out from the subject,
   then each piece breaks away outward, tumbling, falling, nearing you. */
    "void shard(vec2 S, vec2 C) {\n"
    "    float P = u_progress;\n"
    "    float tri = floor(a_id / 3.0), k = a_id - tri * 3.0;\n"
    "    float cell = floor(tri / 2.0), half_ = tri - cell * 2.0;\n"
    "    vec2 cc = vec2(mod(cell, u_grid.x), floor(cell / u_grid.x));\n"
    "    vec2 v0 = shard_corner(cc), v1 = shard_corner(cc + (half_ < 0.5 ? vec2(1.0, 0.0) : vec2(1.0, 1.0)));\n"
    "    vec2 v2 = shard_corner(cc + (half_ < 0.5 ? vec2(1.0, 1.0) : vec2(0.0, 1.0)));\n"
    "    vec2 me = k < 0.5 ? v0 : k < 1.5 ? v1 : v2;\n"
    "    v_bary = k < 0.5 ? vec3(1.0, 0.0, 0.0) : k < 1.5 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);\n"
    "    vec2 cen = (v0 + v1 + v2) / 3.0;\n"
    "    float h = hash12(cc * 2.0 + half_ + 11.0), h2 = hash12(cc + half_ * 7.0 + 23.0), h3 = hash12(cc * 3.0 + half_ + 41.0);\n"
    "    vec2 asp = vec2(S.x / S.y, 1.0);\n"
    "    float dist = length((cen - u_focus.xy) * asp);\n"
    "    float t = max(P - (0.12 + dist * 0.42 + h * 0.08), 0.0);\n"
    "    vec2 away = normalize((cen - u_focus.xy) * asp + vec2(1e-3, 0.0));\n"
    "    vec3 axis = normalize(vec3(h - 0.5, h2 - 0.5, (h3 - 0.5) * 0.5) + vec3(1e-3));\n"
    "    float ang = t * (5.0 + h2 * 7.0), ca = cos(ang), sa = sin(ang);\n"
    "    vec3 rel = vec3((me - cen) * S, 0.0);\n"
    "    rel = rel * ca + cross(axis, rel) * sa + axis * dot(axis, rel) * (1.0 - ca);\n"
    "    vec3 nrm = vec3(0.0, 0.0, 1.0) * ca + cross(axis, vec3(0.0, 0.0, 1.0)) * sa + axis * axis.z * (1.0 - ca);\n"
    "    float persp = 1.0 / max(1.0 - (rel.z + S.y * 0.5 * t) / (S.y * 2.0), 0.2);\n"
    "    vec2 at = u_rect.xy + cen * S + away * S.y * 0.5 * t * (0.6 + h) + vec2(0.0, 3.5 * S.y * t * t);\n"
    "    vec2 p = C + (at - C) * mix(1.0, persp, 0.5) + rel.xy * persp;\n"
    "    v_old = mix(u_old_uv.xy, u_old_uv.zw, me);\n"
    "    v_new = v_old;\n"
    "    v_pos = p;\n"
    "    v_mix = 0.0;\n"
    "    v_alpha = 1.0 - smoothstep(0.25, 0.4, t);\n"
    "    v_crack = smoothstep(dist * 0.3, dist * 0.3 + 0.06, P) * step(t, 0.0001);\n"
    "    float glint = pow(max(dot(nrm, normalize(vec3(-0.5, -0.6, 0.6))), 0.0), 24.0) * step(0.0001, t);\n"
    "    v_bright = 0.7 + 0.3 * abs(nrm.z) + glint * 1.5;\n"
    "    vec3 p1 = vec3(p, 1.0);\n"
    "    float w = dot(u_mw, p1);\n"
    "    vec2 ndc = vec2(dot(u_mx, p1), dot(u_my, p1)) / u_view * 2.0 - w;\n"
    "    gl_Position = vec4(ndc.x, -ndc.y, 0.0, w);\n"
    "    gl_PointSize = 1.0;\n"
    "}\n";

static const char sand_vertex_main[] =
    "void main() {\n"
    "    float TAU = 6.2831853, PI = 3.14159265, P = u_progress;\n"
    "    float role = a_id >= u_count ? 1.0 : 0.0;\n"
    "    float g = a_id - role * u_count;\n"
    "    vec2 cell = vec2(mod(g, u_grid.x), floor(g / u_grid.x));\n"
    "    vec2 uv = (cell + 0.5) / u_grid;\n"
    "    float h = sand_hash(cell, role), h2 = hash12(cell + 31.0), h3 = hash12(cell + 53.0);\n"
    "    vec2 S = u_rect.zw, C = u_rect.xy + S * 0.5, H = u_rect.xy + uv * S;\n"
    "    vec2 dc = uv - 0.5;\n"
    "    vec2 p;\n"
    "    float mixed, alpha = 1.0, bright;\n"
    "    v_bary = vec3(1.0);\n"
    "    v_crack = 0.0;\n"
    "    if (u_kind > 24.5) { shard(S, C); return; }\n"
    "    if (u_kind > 22.5) {\n"
    "        if (!sand_pour(uv, S, H, role, h, h2, h3, p, alpha, bright)) { hide(); return; }\n"
    "        mixed = role;\n"
    "    } else if (u_kind < 20.5) {\n"
    "        float l = sand_local(uv, h, P);\n"
    "        if (l <= 0.0 || l >= 1.0) { hide(); return; }\n"
    "        float form = l < 0.3 ? smoothstep(0.0, 0.3, l) : l < 0.62 ? 1.0 : 1.0 - smoothstep(0.62, 1.0, l);\n"
    "        float depth;\n"
    "        vec2 sp = sand_shape(uv, C, S, h2, h3, l, depth);\n"
    "        float mid = sin(PI * form);\n"
    "        vec2 rel = mix(H, sp, form) - C;\n"
    "        float sw = mid * (0.5 + h2 * 1.1), cs = cos(sw), sn = sin(sw);\n"
    "        p = C + vec2(rel.x * cs - rel.y * sn, rel.x * sn + rel.y * cs);\n"
    "        p += vec2(sin(l * 7.0 + h * TAU), cos(l * 6.0 + h2 * TAU)) * S.y * (0.02 + h3 * 0.025) * mid;\n"
    "        float orb = l * TAU * (1.5 + h2 * 1.5) + h * TAU;\n"
    "        p += vec2(cos(orb), sin(orb)) * (2.0 + h3 * 6.0) * u_grain / 3.0 * mid;\n"
    "        mixed = smoothstep(0.34, 0.58, l + (h - 0.5) * 0.05);\n"
    "        bright = mix(1.0, mix(0.45, 1.25, depth), form) + mid * 0.12;\n"
    "    } else {\n"
    "        float tt = sand_flight(uv, h, P, u_kind, role);\n"
    "        alpha = role > 0.5 ? smoothstep(0.02, 0.15, tt) : 1.0 - smoothstep(0.8, 0.99, tt);\n"
    "        if (tt <= 0.0 || tt >= 1.0 || alpha < 0.004) { hide(); return; }\n"
    "        float e = tt * tt * (3.0 - 2.0 * tt), mid = sin(PI * e);\n"
    "        vec2 p0, p2, w;\n"
    "        if (u_kind < 21.5) {\n" /* Bloom: curved strands out of and into the middle. */
    "            float strand = floor(fract(atan(dc.y, dc.x) / TAU + 1.0 + (h - 0.5) * 0.02) * 24.0);\n"
    "            float pa = (strand + 0.5) / 24.0 * TAU, far = length(S) * 0.8;\n"
    "            float turn = role > 0.5 ? -1.0 : 1.0;\n"
    "            vec2 out_ = C + vec2(cos(pa + 2.2 * turn), sin(pa + 2.2 * turn) * 0.9) * far;\n"
    "            p0 = role > 0.5 ? out_ : H;\n"
    "            p2 = role > 0.5 ? H : out_;\n"
    "            w = C + vec2(cos(pa + 1.1 * turn), sin(pa + 1.1 * turn) * 0.9) * S.y * 0.5;\n"
    "        } else {\n" /* Drift: in bands, off to the right and in from the left. */
    "            float strand = floor(clamp(uv.y + (h - 0.5) * 0.05, 0.0, 0.999) * 24.0);\n"
    "            float sh = hash12(vec2(strand, 3.0)), sh2 = hash12(vec2(strand, 5.0)), m = S.y * 0.4;\n"
    "            p0 = role > 0.5 ? vec2(u_rect.x - m, C.y + (sh2 - 0.5) * S.y * 1.2) : H;\n"
    "            p2 = role > 0.5 ? H : vec2(u_rect.x + S.x + m, C.y + (sh - 0.5) * S.y * 1.2);\n"
    "            w = vec2(mix(p0.x, p2.x, 0.25 + sh2 * 0.5), C.y + (sh - 0.5) * S.y * 0.5);\n"
    "        }\n"
    "        p = mix(mix(p0, w, e), mix(w, p2, e), e);\n"
    "        p += vec2(sin(e * (4.0 + h3 * 5.0) * PI + h * TAU), cos(e * (3.0 + h3 * 4.0) * PI + h2 * TAU))\n"
    "             * S.y * (0.05 + h3 * 0.07) * mid;\n"
    "        mixed = role;\n"
    "        bright = 1.0 + mid * 0.35;\n"
    "    }\n"
    "    v_new = mix(u_new_uv.xy, u_new_uv.zw, uv);\n"
    "    v_old = mix(u_old_uv.xy, u_old_uv.zw, uv);\n"
    "    v_pos = p;\n"
    "    v_mix = mixed;\n"
    "    v_alpha = alpha;\n"
    "    v_bright = bright;\n"
    "    vec3 p1 = vec3(p, 1.0);\n"
    "    float w = dot(u_mw, p1);\n"
    "    vec2 ndc = vec2(dot(u_mx, p1), dot(u_my, p1)) / u_view * 2.0 - w;\n"
    "    gl_Position = vec4(ndc.x, -ndc.y, 0.0, w);\n"
    "    gl_PointSize = u_grain * 1.25;\n"
    "}\n";

static const char sand_fragment[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "uniform sampler2D u_texture;\n"
    "uniform sampler2D u_old;\n"
    "uniform vec4 u_rect;\n"
    "uniform vec4 u_radius;\n"
    "uniform float u_opacity;\n"
    "varying vec2 v_new;\n"
    "varying vec2 v_old;\n"
    "varying vec2 v_pos;\n"
    "varying float v_mix;\n"
    "varying float v_alpha;\n"
    "varying float v_bright;\n"
    "varying vec3 v_bary;\n"
    "varying float v_crack;\n"
    "void main() {\n"
    "    if (v_alpha < 0.004) discard;\n"
    /* Kept inside the picture's rounded corners. */
    "    vec2 hs = u_rect.zw * 0.5;\n"
    "    vec2 p = v_pos - (u_rect.xy + hs);\n"
    "    vec2 rr = p.x > 0.0 ? u_radius.yz : u_radius.xw;\n"
    "    float r = min(p.y > 0.0 ? rr.y : rr.x, min(hs.x, hs.y));\n"
    "    vec2 q = abs(p) - hs + r;\n"
    "    float d = min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;\n"
    "    if (d > 0.0) discard;\n"
    "    vec3 c = mix(texture2D(u_old, v_old).rgb, texture2D(u_texture, v_new).rgb, clamp(v_mix, 0.0, 1.0));\n"
    "    float edge = min(min(v_bary.x, v_bary.y), v_bary.z);\n"
    "    c = mix(c, vec3(1.0), (1.0 - smoothstep(0.0, 0.03, edge)) * v_crack * 0.75);\n"
    "    float a = v_alpha * u_opacity;\n"
    "    gl_FragColor = vec4(clamp(c * v_bright, 0.0, 1.0) * a, a);\n"
    "}\n";

static const char fragment_transition3[] =
/* Cutout: a thin line traces the subject; it fills with flat colour from
   the top down, then the picture comes down over that; last a dark slab
   sweeps across and the new background is behind it. */
    "vec3 t_cutout(vec2 f, vec2 size, float P, float mapped) {\n"
    "    vec3 od = told(f).rgb, nw = tnew(f).rgb;\n"
    "    float s = tsubj(f, mapped, size);\n"
    "    vec3 accent = vec3(0.89, 0.38, 0.18);\n"
    "    float n = vnoise(f * vec2(3.0, 16.0));\n"
    "    float ol = toutline(f, size, mapped, 1.2);\n"
    "    float traced = step(vnoise(f * 4.0 + 2.0), smoothstep(0.0, 0.2, P) * 1.15);\n"
    "    float fill = step(f.y + (n - 0.5) * 0.14, mix(-0.1, 1.15, smoothstep(0.14, 0.42, P)));\n"
    "    float pic = step(f.y + (n - 0.5) * 0.05, mix(-0.1, 1.12, smoothstep(0.34, 0.66, P)));\n"
    "    vec3 sub = mix(accent, nw, pic);\n"
    "    float x = mix(-0.3, 1.35, smoothstep(0.62, 0.98, P)) + (1.0 - f.y) * 0.08;\n"
    "    float past = step(f.x, x - 0.2);\n"
    "    vec3 col = od * (1.0 - 0.15 * smoothstep(0.05, 0.3, P));\n"
    "    col = mix(col, vec3(0.035), step(f.x, x) * (1.0 - past));\n"
    "    col = mix(col, nw, past);\n"
    "    col = mix(col, accent, ol * traced * (1.0 - fill * s) * (1.0 - past));\n"
    "    return mix(col, sub, s * fill);\n"
    "}\n"
/* Ink: the new one's lines sketched over the old one, staggered by their
   reveal time; then it spreads in by reveal time, the subject first, behind
   a rim of liquid glass: along the moving edge the picture bends outward,
   its colours split a little, lit on one side, a soft shadow ahead. */
    "vec3 t_ink(vec2 f, vec2 size, float P) {\n"
    "    vec4 nw = tnew(f), od = told(f), m = tmap(f);\n"
    "    float t = m.g;\n"
    "    float sketch = smoothstep(0.0, 0.22, P - t * 0.3);\n"
    "    float r = (P - 0.28) / 0.72;\n"
    "    float w = 0.012;\n"
    "    float reveal = smoothstep(t - w, t + w, r);\n"
    "    float live = (1.0 - smoothstep(0.9, 1.0, P)) * step(0.0, r);\n"
    "    float rim = exp(-pow((r - t) / (w * 2.4), 2.0)) * live;\n"
    /* The front's way out: where the reveal time grows. */
    "    vec2 e = 2.0 / size;\n"
    "    vec2 grad = vec2(tmap(f + vec2(e.x, 0.0)).g - tmap(f - vec2(e.x, 0.0)).g,\n"
    "                     tmap(f + vec2(0.0, e.y)).g - tmap(f - vec2(0.0, e.y)).g);\n"
    "    vec2 n = grad / max(length(grad), 1e-4);\n"
    "    vec2 bend = n * rim * 0.016 * vec2(size.y / max(size.x, 1.0), 1.0);\n"
    "    vec3 glass = vec3(tnew(f - bend * 1.3).r, tnew(f - bend).g, tnew(f - bend * 0.75).b);\n"
    "    vec3 under = od.rgb * (1.0 - 0.3 * smoothstep(0.0, 0.3, P));\n"
    "    under = mix(under, mix(nw.rgb, vec3(1.0), 0.5), m.r * sketch * (1.0 - reveal) * 0.9);\n"
    "    under *= 1.0 - 0.35 * exp(-pow((r - t + w * 3.0) / (w * 3.0), 2.0)) * live * (1.0 - reveal);\n"
    "    vec3 col = mix(under, glass, reveal);\n"
    "    float lit = pow(max(0.0, dot(n, vec2(-0.6, -0.8))), 2.0);\n"
    "    return col * (1.0 - rim * 0.1) + vec3(lit * rim * reveal * 0.27);\n"
    "}\n"
    "vec4 transition(vec2 f, vec2 size, float P, float kind, float mapped) {\n"
    "    vec3 c;\n"
    "    if (kind > 36.5) c = t_origami(f, size, P);\n"
    "    else if (kind > 35.5) c = t_peel(f, size, P);\n"
    "    else if (kind > 25.5) c = subject2(f, size, P, kind, mapped);\n"
    "    else if (kind > 16.5) c = t_sand(f, P, kind);\n"
    "    else if (kind > 4.5) c = simple(f, size, P, kind);\n"
    "    else if (kind > 3.5) c = t_cutout(f, size, P, mapped);\n"
    "    else if (kind > 2.5) c = t_pencil(f, size, P, mapped);\n"
    "    else if (kind > 1.5) c = t_sketch(f, size, P, mapped);\n"
    "    else if (kind > 0.5) c = t_dust(f, size, P, mapped);\n"
    "    else c = t_ink(f, size, P);\n"
    "    float a = max(tnew(f).a, told(f).a);\n"
    "    return vec4(clamp(c, 0.0, 1.0) * a, a);\n"
    "}\n";

/* The rest of it, main. */
static const char fragment_main[] =
    "void main() {\n"
    "    vec2 hs = u_rect.zw * 0.5;\n"
    "    vec2 p = v_pos - (u_rect.xy + hs);\n"
    "    vec2 rr = p.x > 0.0 ? u_radius.yz : u_radius.xw;\n"
    "    float r = min(p.y > 0.0 ? rr.y : rr.x, min(hs.x, hs.y));\n"
    "    vec2 q = abs(p) - hs + r;\n"
    "    float d = min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;\n"
    "    if (u_shape0.x > 0.5 || u_shape1.x > 0.5)\n"
    "        d = mix(shape_d(u_shape0, u_turn.x, p, hs, d), shape_d(u_shape1, u_turn.y, p, hs, d), u_morph);\n"
    "    float cover = clamp(0.5 - d, 0.0, 1.0);\n"
    "    vec4 color;\n"
    "    if (u_mode < 0.5) {\n"
    "        vec4 fill = u_fill;\n"
    "        if (u_gradient > 0.5) {\n"
    "            float extent = abs(u_rect.z * u_dir.x) + abs(u_rect.w * u_dir.y);\n"
    "            float t = clamp(dot(p, u_dir) / max(extent, 1.0) + 0.5, 0.0, 1.0);\n"
    "            fill = mix(u_fill, u_fill2, t);\n"
    "        }\n"
    "        float inner = u_border > 0.0 ? clamp(0.5 - (d + u_border), 0.0, 1.0) : cover;\n"
    "        float dash = u_dash.x > 0.0 ? dashed(p, hs, r) : 1.0;\n"
    "        color = fill * inner + u_border_color * (cover - inner) * dash;\n"
    "    } else if (u_mode < 1.5) {\n"
    "        color = u_fill * texture2D(u_texture, v_uv).a;\n"
    "    } else if (u_mode < 2.5) {\n"
    "        color = texture2D(u_texture, v_uv) * cover;\n"
    "    } else if (u_mode > 5.5) {\n"
    "        color = wave_line(p, hs);\n"
    "    } else if (u_mode > 4.5) {\n"
    "        vec2 f = (v_uv - u_new_uv.xy) / max(u_new_uv.zw - u_new_uv.xy, vec2(1e-6));\n"
    "        color = transition(f, u_rect.zw, u_progress, abs(u_kind), step(0.0, u_kind)) * cover;\n"
    ;

/* main, continued: the arcs and the shadows. */
static const char fragment_main2[] =
    "    } else if (u_mode > 3.5) {\n"
    /* An arc: u_radius is from and to (turns from the top, clockwise) and
       the thickness; round caps. */
    "        float t = u_radius.z;\n"
    "        float ring = min(hs.x, hs.y) - t * 0.5 - u_radius.w;\n"
    "        float span = u_radius.y - u_radius.x;\n"
    "        float ad;\n"
    "        if (span >= 0.9999) {\n"
    "            ad = wavy_ring(p, ring, t);\n"
    "        } else {\n"
    "            float a = atan(p.x, -p.y) / 6.2831853;\n"
    "            float rel = fract(a - u_radius.x);\n"
    "            if (rel <= span) {\n"
    "                ad = wavy_ring(p, ring, t);\n"
    "            } else {\n"
    "                float a0 = u_radius.x * 6.2831853, a1 = u_radius.y * 6.2831853;\n"
    "                float r0 = ring + u_wave.x * sin(u_wave.y * a0 + u_wave.z);\n"
    "                float r1 = ring + u_wave.x * sin(u_wave.y * a1 + u_wave.z);\n"
    "                vec2 c0 = r0 * vec2(sin(a0), -cos(a0)), c1 = r1 * vec2(sin(a1), -cos(a1));\n"
    "                ad = min(length(p - c0), length(p - c1)) - t * 0.5;\n"
    "            }\n"
    "        }\n"
    "        color = u_fill * (span > 0.0 ? clamp(0.5 - ad, 0.0, 1.0) : 0.0);\n"
    "    } else {\n"
    /* A Gaussian blur of the shape, from the distance: 1 - Φ(d / σ). */
    "        float x = d / (max(u_border, 0.5) * 1.41421356);\n"
    "        float t = 1.0 / (1.0 + 0.3275911 * abs(x));\n"
    "        float e = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t\n"
    "                  + 0.254829592) * t * exp(-x * x);\n"
    "        color = u_fill * (0.5 - 0.5 * sign(x) * e);\n"
    "    }\n"
    "    vec2 screen = vec2(gl_FragCoord.x, u_view_f.y - gl_FragCoord.y);\n"
    "    if (u_clips > 0.5) color *= clip_cover(0, screen);\n"
    "    if (u_clips > 1.5) color *= clip_cover(1, screen);\n"
    "    gl_FragColor = color * u_opacity;\n"
    "}\n";

static GLuint shader(GLenum type, const char *const *sources, int count)
{
    GLuint id = glCreateShader(type);
    glShaderSource(id, count, sources, NULL);
    glCompileShader(id);
    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(id, sizeof log, NULL, log);
        fprintf(stderr, "callia-picker: shader: %s\n", log);
        glDeleteShader(id);
        return 0;
    }
    return id;
}

static bool gl_ready(void)
{
    if (gl.ready)
        return true;
    const char *const vertex_parts[] = {vertex_source};
    const char *const fragment_parts[] = {fragment_source, fragment_noise, fragment_waves, fragment_transition1, fragment_transition2, fragment_simple1, fragment_simple2, fragment_simple3, fragment_subject_a1, fragment_subject_a2, fragment_subject_b1, fragment_subject_b2, fragment_subject_c1, fragment_subject_c2, fragment_paper1, sand_common, fragment_sand, fragment_transition3, fragment_main, fragment_main2};
    GLuint vertex = shader(GL_VERTEX_SHADER, vertex_parts, 1);
    GLuint fragment = shader(GL_FRAGMENT_SHADER, fragment_parts, (int)(sizeof fragment_parts / sizeof *fragment_parts));
    if (!vertex || !fragment)
        return false;
    gl.program = glCreateProgram();
    glAttachShader(gl.program, vertex);
    glAttachShader(gl.program, fragment);
    glLinkProgram(gl.program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint ok = 0;
    glGetProgramiv(gl.program, GL_LINK_STATUS, &ok);
    if (!ok) {
        fprintf(stderr, "callia-picker: the shader program won't link\n");
        return false;
    }
    gl.a_corner = glGetAttribLocation(gl.program, "a_corner");
#define UNIFORM(name) gl.name = glGetUniformLocation(gl.program, #name)
    UNIFORM(u_box);
    UNIFORM(u_view);
    UNIFORM(u_uv);
    UNIFORM(u_rect);
    UNIFORM(u_radius);
    UNIFORM(u_fill);
    UNIFORM(u_fill2);
    UNIFORM(u_dir);
    UNIFORM(u_gradient);
    UNIFORM(u_border);
    UNIFORM(u_border_color);
    UNIFORM(u_mode);
    UNIFORM(u_wave);
    UNIFORM(u_dash);
    UNIFORM(u_shape0);
    UNIFORM(u_shape1);
    UNIFORM(u_turn);
    UNIFORM(u_morph);
    UNIFORM(u_texture);
    UNIFORM(u_old);
    UNIFORM(u_map);
    UNIFORM(u_new_uv);
    UNIFORM(u_old_uv);
    UNIFORM(u_progress);
    UNIFORM(u_kind);
    UNIFORM(u_grid);
    UNIFORM(u_focus);
    UNIFORM(u_mapg);
    UNIFORM(u_opacity);
    UNIFORM(u_mx);
    UNIFORM(u_my);
    UNIFORM(u_mw);
    UNIFORM(u_clips);
    UNIFORM(u_view_f);
#undef UNIFORM
#define UNIFORM(name)                                                                                                  \
    gl.name[0] = glGetUniformLocation(gl.program, #name "[0]");                                                         \
    gl.name[1] = glGetUniformLocation(gl.program, #name "[1]")
    UNIFORM(u_clip_inv);
    UNIFORM(u_clip_rect);
    UNIFORM(u_clip_radius);
    UNIFORM(u_clip_circle);
    UNIFORM(u_clip_fade);
#undef UNIFORM
    static const GLfloat corners[] = {0, 0, 1, 0, 0, 1, 1, 1};
    glGenBuffers(1, &gl.quad);
    glBindBuffer(GL_ARRAY_BUFFER, gl.quad);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    gl.ready = true;
    return true;
}

/* Fonts and text */

static DeskFont *font_get(const char *pattern, double pixel_size)
{
    pixel_size = round(pixel_size * 64) / 64;
    for (size_t i = 0; i < gl.font_count; ++i) {
        if (gl.fonts[i].pixel_size == pixel_size && strcmp(gl.fonts[i].pattern, pattern) == 0)
            return gl.fonts[i].font;
    }
    struct font_entry *grown = realloc(gl.fonts, (gl.font_count + 1) * sizeof *gl.fonts);
    if (!grown)
        return NULL;
    gl.fonts = grown;
    char error[256];
    DeskFont *font = desk_font_open(pattern, pixel_size, error, sizeof error);
    if (!font)
        fprintf(stderr, "callia-picker: %s\n", error);
    gl.fonts[gl.font_count++] = (struct font_entry){strdup(pattern), pixel_size, font};
    return font;
}

struct DeskFont *render_font(const char *pattern, double pixel_size)
{
    return font_get(pattern, pixel_size);
}

void render_text_size(const char *font_pattern, float size, double scale, const char *text, float *width,
                      float *height)
{
    DeskFont *font = font_get(font_pattern, size * scale);
    if (!font) {
        *width = *height = 0;
        return;
    }
    *width = (float)(desk_text_width(font, text, strlen(text)) / scale);
    *height = (float)(desk_font_metrics(font).height / scale);
}

float render_text_width(const char *font_pattern, float size, double scale, const char *text, size_t length)
{
    DeskFont *font = font_get(font_pattern, size * scale);
    return font ? (float)(desk_text_width(font, text, length) / scale) : 0;
}

size_t render_text_offset(const char *font_pattern, float size, double scale, const char *text, float x)
{
    DeskFont *font = font_get(font_pattern, size * scale);
    size_t length = strlen(text);
    if (!font || x <= 0)
        return 0;
    /* The character boundary nearest x. */
    size_t fit = desk_text_fit(font, text, length, (int)(x * scale));
    if (fit >= length)
        return length;
    const char *next = text + fit;
    desk_utf8_next(&next, text + length);
    size_t after = (size_t)(next - text);
    double left = desk_text_width(font, text, fit) / scale, right = desk_text_width(font, text, after) / scale;
    return x - left < right - x ? fit : after;
}

static void text_entry_free(struct text_entry *entry)
{
    if (entry->texture)
        glDeleteTextures(1, &entry->texture);
    free(entry->font);
    free(entry->text);
}

static void texts_clear(void)
{
    for (size_t i = 0; i < gl.text_count; ++i)
        text_entry_free(&gl.texts[i]);
    free(gl.texts);
    gl.texts = NULL;
    gl.text_count = gl.text_capacity = 0;
}

/* The text rendered white into an alpha texture, at the size it's drawn. */
static struct text_entry *text_get(const char *font_pattern, double pixel_size, const char *text)
{
    for (size_t i = 0; i < gl.text_count; ++i) {
        struct text_entry *entry = &gl.texts[i];
        if (entry->pixel_size == pixel_size && strcmp(entry->text, text) == 0 && strcmp(entry->font, font_pattern) == 0) {
            entry->used = now_seconds();
            return entry;
        }
    }
    DeskFont *font = font_get(font_pattern, pixel_size);
    if (!font)
        return NULL;
    DeskFontMetrics metrics = desk_font_metrics(font);
    size_t length = strlen(text);
    int pad = (int)ceil(pixel_size / 4) + 1;
    int text_width = desk_text_width(font, text, length);
    int width = text_width + 2 * pad, height = metrics.height + 2 * pad;
    if (text_width <= 0 || width > 16384 || height > 16384)
        return NULL;
    uint32_t *pixels = calloc((size_t)width * (size_t)height, sizeof *pixels);
    unsigned char *alpha = malloc((size_t)width * (size_t)height);
    if (!pixels || !alpha) {
        free(pixels);
        free(alpha);
        return NULL;
    }
    DeskCanvas canvas = desk_canvas(pixels, width, height);
    desk_text_draw(font, &canvas, pad, pad + metrics.ascent, text, length, 0xffffffff);
    for (size_t i = 0; i < (size_t)width * (size_t)height; ++i)
        alpha[i] = (unsigned char)(pixels[i] >> 24);
    free(pixels);

    if (gl.text_count == gl.text_capacity) {
        size_t capacity = gl.text_capacity ? gl.text_capacity * 2 : 64;
        struct text_entry *grown = realloc(gl.texts, capacity * sizeof *grown);
        if (!grown) {
            free(alpha);
            return NULL;
        }
        gl.texts = grown;
        gl.text_capacity = capacity;
    }
    struct text_entry *entry = &gl.texts[gl.text_count];
    *entry = (struct text_entry){strdup(font_pattern), pixel_size, strdup(text), 0, width, height, pad,
                                 metrics.height, now_seconds()};
    if (!entry->font || !entry->text) {
        text_entry_free(entry);
        free(alpha);
        return NULL;
    }
    glGenTextures(1, &entry->texture);
    glBindTexture(GL_TEXTURE_2D, entry->texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, width, height, 0, GL_ALPHA, GL_UNSIGNED_BYTE, alpha);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(alpha);
    gl.text_count++;
    return entry;
}

/* Images */

static void images_clear(void)
{
    for (size_t i = 0; i < gl.image_count; ++i) {
        if (gl.images[i].texture)
            glDeleteTextures(1, &gl.images[i].texture);
        video_close(gl.images[i].video);
        free(gl.images[i].pixels);
        free(gl.images[i].path);
    }
    free(gl.images);
    gl.images = NULL;
    gl.image_count = gl.image_capacity = 0;
}

/* An SVG drawn at SVG_SIZE pixels on its longer side (icons, mostly),
   into premultiplied RGBA as desk_image_load gives. */
#define SVG_SIZE 256

static bool is_svg(const char *path)
{
    size_t n = strlen(path);
    return n > 4 && strcasecmp(path + n - 4, ".svg") == 0;
}

static bool svg_load(const char *path, DeskImage *image, char *error, size_t error_size)
{
    GError *problem = NULL;
    RsvgHandle *handle = rsvg_handle_new_from_file(path, &problem);
    if (!handle) {
        snprintf(error, error_size, "SVG: %s", problem ? problem->message : "can't read it");
        if (problem)
            g_error_free(problem);
        return false;
    }
    double w = 0, h = 0;
    if (!rsvg_handle_get_intrinsic_size_in_pixels(handle, &w, &h) || w <= 0 || h <= 0)
        w = h = SVG_SIZE;
    double fit = SVG_SIZE / fmax(w, h);
    int width = (int)fmax(1, round(w * fit)), height = (int)fmax(1, round(h * fit));
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_t *cairo = cairo_create(surface);
    RsvgRectangle viewport = {0, 0, width, height};
    bool drawn = rsvg_handle_render_document(handle, cairo, &viewport, &problem);
    cairo_destroy(cairo);
    g_object_unref(handle);
    if (!drawn || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        snprintf(error, error_size, "SVG: %s", problem ? problem->message : "can't draw it");
        if (problem)
            g_error_free(problem);
        cairo_surface_destroy(surface);
        return false;
    }
    cairo_surface_flush(surface);
    unsigned char *pixels = malloc((size_t)width * (size_t)height * 4);
    if (!pixels) {
        snprintf(error, error_size, "out of memory");
        cairo_surface_destroy(surface);
        return false;
    }
    /* Cairo's ARGB32 is premultiplied, a native-endian 32-bit word per pixel. */
    const unsigned char *data = cairo_image_surface_get_data(surface);
    int stride = cairo_image_surface_get_stride(surface);
    for (int y = 0; y < height; ++y) {
        const uint32_t *row = (const uint32_t *)(data + (size_t)y * (size_t)stride);
        for (int x = 0; x < width; ++x) {
            uint32_t p = row[x];
            unsigned char *out = pixels + ((size_t)y * (size_t)width + (size_t)x) * 4;
            out[0] = (unsigned char)(p >> 16), out[1] = (unsigned char)(p >> 8), out[2] = (unsigned char)p;
            out[3] = (unsigned char)(p >> 24);
        }
    }
    cairo_surface_destroy(surface);
    *image = (DeskImage){.width = (uint32_t)width, .height = (uint32_t)height, .pixels = pixels, .orientation = 1};
    return true;
}

/* Any image callia draws: SVG through librsvg, the rest through desk. */
/* Images given as pixels rather than files, under memory: names. */
struct memory_image {
    char *name;
    unsigned char *pixels; /* Premultiplied RGBA. */
    int width, height;
};

static struct memory_image *memory_images;
static size_t memory_count;

static struct memory_image *memory_find(const char *name)
{
    for (size_t i = 0; i < memory_count; ++i) {
        if (strcmp(memory_images[i].name, name) == 0)
            return &memory_images[i];
    }
    return NULL;
}

/* Forget a drawn copy, so the next draw takes the new pixels. */
static void image_forget(const char *path)
{
    for (size_t i = 0; i < gl.image_count; ++i) {
        if (strcmp(gl.images[i].path, path) != 0)
            continue;
        if (gl.images[i].texture)
            glDeleteTextures(1, &gl.images[i].texture);
        video_close(gl.images[i].video);
        free(gl.images[i].pixels);
        free(gl.images[i].path);
        gl.images[i] = gl.images[--gl.image_count];
        return;
    }
}

bool render_image_put(const char *name, const unsigned char *pixels, int width, int height)
{
    if (strncmp(name, "memory:", 7) != 0 || width <= 0 || height <= 0)
        return false;
    size_t bytes = (size_t)width * (size_t)height * 4;
    unsigned char *copy = malloc(bytes);
    if (!copy)
        return false;
    memcpy(copy, pixels, bytes);
    struct memory_image *image = memory_find(name);
    if (!image) {
        struct memory_image *grown = realloc(memory_images, (memory_count + 1) * sizeof *grown);
        char *owned = strdup(name);
        if (!grown || !owned) {
            if (grown)
                memory_images = grown;
            free(owned);
            free(copy);
            return false;
        }
        memory_images = grown;
        image = &memory_images[memory_count++];
        *image = (struct memory_image){.name = owned};
    }
    free(image->pixels);
    image->pixels = copy;
    image->width = width;
    image->height = height;
    image_forget(name);
    return true;
}

bool render_image_known(const char *name)
{
    return memory_find(name) != NULL;
}

void render_image_drop(const char *name)
{
    struct memory_image *image = memory_find(name);
    if (!image)
        return;
    free(image->name);
    free(image->pixels);
    *image = memory_images[--memory_count];
    image_forget(name);
}

static bool image_decode(const char *path, DeskImage *image, char *error, size_t error_size)
{
    if (strncmp(path, "memory:", 7) == 0) {
        const struct memory_image *m = memory_find(path);
        size_t bytes = m ? (size_t)m->width * (size_t)m->height * 4 : 0;
        if (!m || !m->pixels || !(image->pixels = malloc(bytes))) {
            snprintf(error, error_size, "no such image");
            return false;
        }
        memcpy(image->pixels, m->pixels, bytes);
        image->width = (unsigned)m->width;
        image->height = (unsigned)m->height;
        image->orientation = 1;
        return true;
    }
    if (is_svg(path))
        return svg_load(path, image, error, error_size);
    FILE *file = fopen(path, "rb");
    if (!file) {
        snprintf(error, error_size, "can't open it");
        return false;
    }
    bool ok = desk_image_load(file, image, IMAGE_BYTES, DESK_IMAGE_SHRINK, error, error_size);
    fclose(file);
    return ok;
}

/* The image's entry, decoded on first use. Failures are remembered so a
   missing file isn't read on every layout. */
static struct image_entry *image_get(const char *path)
{
    for (size_t i = 0; i < gl.image_count; ++i) {
        if (strcmp(gl.images[i].path, path) == 0)
            return &gl.images[i];
    }
    if (gl.image_count == gl.image_capacity) {
        size_t capacity = gl.image_capacity ? gl.image_capacity * 2 : 16;
        struct image_entry *grown = realloc(gl.images, capacity * sizeof *grown);
        if (!grown)
            return NULL;
        gl.images = grown;
        gl.image_capacity = capacity;
    }
    struct image_entry *entry = &gl.images[gl.image_count];
    *entry = (struct image_entry){.path = strdup(path), .failed = true, .used = now_seconds()};
    if (!entry->path)
        return NULL;
    gl.image_count++;
    if (video_is(path)) {
        /* Played: its frames come from video.c as it's drawn. */
        entry->failed = false;
        entry->video = video_open(path);
        return entry;
    }
    DeskImage image;
    char error[256];
    if (image_decode(path, &image, error, sizeof error)) {
        entry->failed = false;
        entry->width = (int)image.width;
        entry->height = (int)image.height;
        entry->pixels = image.pixels;
        size_t length = strlen(path);
        if (length > 4 && strcmp(path + length - 4, "/map") == 0) {
            /* The subject is the blue channel: its weighted middle and area. */
            double sum = 0, sx = 0, sy = 0;
            for (unsigned y = 0; y < image.height; y += 2)
                for (unsigned x = 0; x < image.width; x += 2) {
                    double b = image.pixels[((size_t)y * image.width + x) * 4 + 2] / 255.0;
                    sum += b, sx += b * x, sy += b * y;
                }
            double cells = ceil(image.width / 2.0) * ceil(image.height / 2.0);
            if (sum > cells * 0.002) {
                entry->has_focus = true;
                entry->focus[0] = (float)(sx / sum / image.width);
                entry->focus[1] = (float)(sy / sum / image.height);
                double area = sum / cells * image.width * image.height;
                entry->focus[2] = (float)(sqrt(area / 3.14159265) / image.height);
            }
        }
    } else {
        fprintf(stderr, "callia-picker: %s: %s\n", path, error);
    }
    return entry;
}

bool render_image_size(const char *path, int *width, int *height)
{
    struct image_entry *entry = image_get(path);
    if (!entry || entry->failed)
        return false;
    if (video_is(path)) {
        if (!entry->video || !video_take(entry->video, &entry->width, &entry->height, NULL, NULL))
            return false;
    }
    *width = entry->width;
    *height = entry->height;
    return true;
}

/* A video's new frame into its texture: video.c calls it, its lock held. */
static void video_upload(void *data, const unsigned char *pixels, int width, int height)
{
    struct image_entry *entry = data;
    if (!entry->texture) {
        glGenTextures(1, &entry->texture);
        entry->texture_width = entry->texture_height = 0;
    }
    glBindTexture(GL_TEXTURE_2D, entry->texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (entry->texture_width != width || entry->texture_height != height) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        entry->texture_width = width;
        entry->texture_height = height;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    }
}

static GLuint image_texture(struct image_entry *entry)
{
    entry->used = now_seconds();
    if (video_is(entry->path)) {
        if (!entry->video && !(entry->video = video_open(entry->path)))
            return 0;
        if (!video_take(entry->video, &entry->width, &entry->height, video_upload, entry)) {
            if (video_failed(entry->video))
                entry->failed = true;
            return 0;
        }
        return entry->texture;
    }
    if (entry->texture || entry->failed)
        return entry->texture;
    if (!entry->pixels) {
        /* Trimmed: decode again. */
        DeskImage image;
        char error[256];
        if (!image_decode(entry->path, &image, error, sizeof error)) {
            entry->failed = true;
            return 0;
        }
        entry->pixels = image.pixels;
        entry->width = (int)image.width;
        entry->height = (int)image.height;
    }
    glGenTextures(1, &entry->texture);
    glBindTexture(GL_TEXTURE_2D, entry->texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, entry->width, entry->height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 entry->pixels);
    if (gl.es3) {
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    } else {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(entry->pixels);
    entry->pixels = NULL;
    /* A memory: image's pixels live in one place: on the GPU now. render_trim
       reads them back before it lets the texture go. */
    if (strncmp(entry->path, "memory:", 7) == 0) {
        struct memory_image *m = memory_find(entry->path);
        if (m) {
            free(m->pixels);
            m->pixels = NULL;
        }
    }
    return entry->texture;
}

/* A memory: image's texture back into its pixels, before the texture goes. */
static void memory_read_back(struct image_entry *entry)
{
    struct memory_image *m = memory_find(entry->path);
    if (!m || m->pixels)
        return;
    size_t bytes = (size_t)entry->width * (size_t)entry->height * 4;
    unsigned char *pixels = malloc(bytes);
    if (!pixels)
        return;
    GLint previous = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
    GLuint framebuffer;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, entry->texture, 0);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) {
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, entry->width, entry->height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)previous);
    glDeleteFramebuffers(1, &framebuffer);
    if (!ok) {
        free(pixels);
        return;
    }
    m->pixels = pixels;
}

/* When the image was last drawn; 0 when it hasn't been, or isn't known. */
double render_image_drawn(const char *name)
{
    for (size_t i = 0; i < gl.image_count; ++i) {
        if (strcmp(gl.images[i].path, name) == 0)
            return gl.images[i].texture ? gl.images[i].used : 0;
    }
    return 0;
}

void render_trim(void)
{
    double now = now_seconds();
    size_t kept = 0;
    for (size_t i = 0; i < gl.text_count; ++i) {
        if (now - gl.texts[i].used > TEXT_SECONDS)
            text_entry_free(&gl.texts[i]);
        else
            gl.texts[kept++] = gl.texts[i];
    }
    gl.text_count = kept;
    rich_trim(now);
    for (size_t i = 0; i < gl.image_count; ++i) {
        struct image_entry *entry = &gl.images[i];
        if (now - entry->used > IMAGE_SECONDS && entry->texture) {
            if (strncmp(entry->path, "memory:", 7) == 0)
                memory_read_back(entry);
            glDeleteTextures(1, &entry->texture);
            entry->texture = 0;
            /* A video not drawn for a while: its player goes too. */
            video_close(entry->video);
            entry->video = NULL;
        }
    }
}

/* Drawing */

/* A projective transform by rows: x' = (m0 x + m1 y + m2) / w, y' = (m3 x +
   m4 y + m5) / w, w = m6 x + m7 y + m8. */
typedef struct {
    float m[9];
} Matrix;

static const Matrix identity = {{1, 0, 0, 0, 1, 0, 0, 0, 1}};

static Matrix multiply(Matrix a, Matrix b)
{
    Matrix out;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c)
            out.m[3 * r + c] = a.m[3 * r] * b.m[c] + a.m[3 * r + 1] * b.m[3 + c] + a.m[3 * r + 2] * b.m[6 + c];
    }
    return out;
}

static Matrix inverse(Matrix a)
{
    const float *m = a.m;
    Matrix i = {{
        m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
        m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
        m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3],
    }};
    float det = m[0] * i.m[0] + m[1] * i.m[3] + m[2] * i.m[6];
    if (fabsf(det) < 1e-12f)
        return identity;
    for (int k = 0; k < 9; ++k)
        i.m[k] /= det;
    return i;
}

static void set_matrix(const Matrix *matrix)
{
    memcpy(gl.matrix, matrix->m, sizeof gl.matrix);
    glUniform3f(gl.u_mx, matrix->m[0], matrix->m[1], matrix->m[2]);
    glUniform3f(gl.u_my, matrix->m[3], matrix->m[4], matrix->m[5]);
    glUniform3f(gl.u_mw, matrix->m[6], matrix->m[7], matrix->m[8]);
}

/* A shaped clip: what the fragment shader cuts to, in a widget's frame. */
struct shaped_clip {
    Matrix inverse;        /* Screen to the widget's frame. */
    float rect[4];         /* Rounded rectangle; width 0: none. */
    float radius[4];
    float circle[3];       /* Center and radius; radius < 0: none. */
    float fade[4];         /* The rectangle's top, bottom, left and right fading over this many pixels; 0: none. */
};

#define MAX_SHAPED_CLIPS 2

struct draw {
    double scale;
    /* The scissor in buffer pixels, top-left origin; right and bottom exclusive. */
    int clip[4];
    Matrix matrix;
    bool transformed; /* matrix isn't the identity. */
    /* The innermost shaped clips, outermost first; older ones fall back
       to the scissor alone. */
    struct shaped_clip shaped[MAX_SHAPED_CLIPS];
    int shaped_count;
};

static void set_clips(const struct draw *draw)
{
    glUniform1f(gl.u_clips, (float)draw->shaped_count);
    for (int i = 0; i < draw->shaped_count; ++i) {
        const struct shaped_clip *c = &draw->shaped[i];
        /* GLSL's mat3 is by columns. */
        const float *m = c->inverse.m;
        float columns[9] = {m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]};
        glUniformMatrix3fv(gl.u_clip_inv[i], 1, GL_FALSE, columns);
        glUniform4fv(gl.u_clip_rect[i], 1, c->rect);
        glUniform4fv(gl.u_clip_radius[i], 1, c->radius);
        glUniform3fv(gl.u_clip_circle[i], 1, c->circle);
        glUniform4fv(gl.u_clip_fade[i], 1, c->fade);
    }
}

typedef struct {
    float x, y, w, h;
} Rect;

static void premultiplied(GLint location, Color color, float opacity)
{
    float a = color.a * opacity;
    glUniform4f(location, color.r * a, color.g * a, color.b * a, a);
}

static void set_scissor(const int clip[4])
{
    int width = clip[2] - clip[0], height = clip[3] - clip[1];
    glScissor(clip[0], gl.view_height - clip[3], width > 0 ? width : 0, height > 0 ? height : 0);
}

/* A node's box in buffer pixels, snapped so edges land on pixels. */
static Rect snapped(const Node *node, double scale)
{
    float x0 = (float)round(node->x * scale), y0 = (float)round(node->y * scale);
    float x1 = (float)round((node->x + node->w) * scale), y1 = (float)round((node->y + node->h) * scale);
    return (Rect){x0, y0, x1 - x0, y1 - y0};
}

static void quad(Rect box, Rect shape, const float uv[4])
{
    glUniform4f(gl.u_box, box.x, box.y, box.w, box.h);
    glUniform4f(gl.u_rect, shape.x, shape.y, shape.w, shape.h);
    glUniform4f(gl.u_uv, uv[0], uv[1], uv[2], uv[3]);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static const float no_uv[4] = {0, 0, 1, 1};

/* The node's shape, or the rectangle: before every draw that uses the
   distance (a shape, its shadow, an image cut to it). */
static void shape_uniforms(const Node *node)
{
    int to = node ? (int)node->shape : 0, from = node ? (int)node->shape_from : 0;
    if (to < 0 || to >= shape_count)
        to = 0;
    if (from < 0 || from >= shape_count)
        from = 0;
    const ShapeSpec *a = &shapes[from], *b = &shapes[to];
    glUniform4f(gl.u_shape0, a->kind, a->sides, a->amount, a->soft);
    glUniform4f(gl.u_shape1, b->kind, b->sides, b->amount, b->soft);
    glUniform2f(gl.u_turn, a->turn, b->turn);
    glUniform1f(gl.u_morph, node && from != to ? node->morph : 1);
}

static void draw_shape(const Node *node, Rect r, double scale, float opacity)
{
    bool fill = node->background.a > 0 || (node->has_gradient && node->gradient.a > 0);
    bool border = node->border > 0 && node->border_color.a > 0;
    if (!fill && !border)
        return;
    glUniform1f(gl.u_mode, 0);
    shape_uniforms(node);
    glUniform4f(gl.u_radius, (float)(node->radius[0] * scale), (float)(node->radius[1] * scale),
                (float)(node->radius[2] * scale), (float)(node->radius[3] * scale));
    premultiplied(gl.u_fill, node->background, opacity);
    if (node->has_gradient) {
        premultiplied(gl.u_fill2, node->gradient, opacity);
        double angle = node->gradient_angle * M_PI / 180;
        glUniform2f(gl.u_dir, (float)cos(angle), (float)sin(angle));
    }
    glUniform1f(gl.u_gradient, node->has_gradient ? 1 : 0);
    glUniform1f(gl.u_border, border ? (float)(node->border * scale) : 0);
    glUniform2f(gl.u_dash, (float)(node->border_dash[0] * scale), (float)(node->border_dash[1] * scale));
    premultiplied(gl.u_border_color, border ? node->border_color : (Color){0, 0, 0, 0}, opacity);
    glUniform1f(gl.u_opacity, 1);
    Rect box = {r.x - 1, r.y - 1, r.w + 2, r.h + 2}; /* Room for the antialiased edge. */
    quad(box, r, no_uv);
}

static void draw_shadow(const Node *node, Rect r, double scale, float opacity)
{
    const Shadow *shadow = &node->shadow;
    if (shadow->color.a <= 0)
        return;
    float sigma = (float)(shadow->blur * scale / 2), spread = (float)(shadow->spread * scale);
    Rect shape = {r.x + (float)(shadow->x * scale) - spread, r.y + (float)(shadow->y * scale) - spread,
                  r.w + 2 * spread, r.h + 2 * spread};
    if (shape.w <= 0 || shape.h <= 0)
        return;
    float reach = 3 * sigma + 1;
    Rect box = {shape.x - reach, shape.y - reach, shape.w + 2 * reach, shape.h + 2 * reach};
    glUniform1f(gl.u_mode, 3);
    shape_uniforms(node);
    float radius[4];
    for (int i = 0; i < 4; ++i)
        radius[i] = fmaxf(0, (float)(node->radius[i] * scale) + spread);
    glUniform4f(gl.u_radius, radius[0], radius[1], radius[2], radius[3]);
    premultiplied(gl.u_fill, shadow->color, opacity);
    glUniform1f(gl.u_border, sigma);
    glUniform1f(gl.u_opacity, 1);
    quad(box, shape, no_uv);
}

static void fill_rect(Rect r, Color color, float radius, double scale, float opacity);

/* Lines of runs from the top left, each run its own texture; underlines
   and links' color from the runs. */
static void draw_rich(const Node *node, const RichLayout *rich, Rect r, double scale, float opacity)
{
    double pixel = round(node->size * scale * 64) / 64;
    float left = r.x + (float)(node->padding[3] * scale), top = r.y + (float)(node->padding[0] * scale);
    float line_height = (float)(rich->line_height * scale);
    for (int l = 0; l < rich->line_count; ++l) {
        const RichLine *line = &rich->lines[l];
        float y = (float)round(top + l * line_height);
        for (int i = 0; i < line->run_count; ++i) {
            const RichRun *run = &line->runs[i];
            Color color = run->link >= 0 ? node->link_color : node->color;
            if (color.a <= 0)
                continue;
            float x = (float)round(left + run->x * scale);
            if (run->underline || run->link >= 0) {
                float thickness = (float)fmax(1, round(scale));
                Rect under = {x, (float)round(y + rich->ascent * scale + 2 * scale), (float)(run->width * scale),
                              thickness};
                fill_rect(under, color, 0, scale, opacity);
            }
            struct text_entry *entry = text_get(run->font, pixel, run->text);
            if (!entry)
                continue;
            glBindTexture(GL_TEXTURE_2D, entry->texture);
            glUniform1f(gl.u_mode, 1);
            premultiplied(gl.u_fill, color, opacity);
            glUniform1f(gl.u_opacity, 1);
            Rect box = {x - (float)entry->pad, y - (float)entry->pad, (float)entry->width, (float)entry->height};
            quad(box, box, no_uv);
        }
    }
}

/* A marquee's place now: it rests at the start for MARQUEE_REST seconds,
   then moves left at its speed until the copy after the gap is where it
   began, and again. In buffer pixels. */
#define MARQUEE_GAP 40
#define MARQUEE_REST 1.6
static float marquee_offset(const Node *node, double scale)
{
    double travel = node->text_w + MARQUEE_GAP, period = MARQUEE_REST + travel / node->marquee;
    double phase = fmod(now_seconds(), period);
    return phase < MARQUEE_REST ? 0 : (float)((phase - MARQUEE_REST) * node->marquee * scale);
}

static void draw_text(const Node *node, Rect r, double scale, float opacity)
{
    const RichLayout *rich = node_rich(node, scale);
    if (rich) {
        draw_rich(node, rich, r, scale, opacity);
        return;
    }
    if (!node->text[0] || node->color.a <= 0)
        return;
    struct text_entry *entry = text_get(node->font, round(node->size * scale * 64) / 64, node->text);
    if (!entry)
        return;
    glBindTexture(GL_TEXTURE_2D, entry->texture);
    glUniform1f(gl.u_mode, 1);
    premultiplied(gl.u_fill, node->color, opacity);
    glUniform1f(gl.u_opacity, 1);
    float x = r.x - (float)entry->pad;
    float y = (float)round(r.y + (r.h - (float)entry->line_height) / 2) - (float)entry->pad;
    if (node_marqueeing(node)) {
        /* Two copies a gap apart, so one follows the other round. */
        float off = marquee_offset(node, scale);
        float travel = (float)((node->text_w + MARQUEE_GAP) * scale);
        x = (float)round(x - off);
        Rect second = {x + travel, y, (float)entry->width, (float)entry->height};
        quad(second, second, no_uv);
    }
    Rect box = {x, y, (float)entry->width, (float)entry->height};
    quad(box, box, no_uv);
}

/* A plain rectangle in buffer pixels, through the shape shader. */
static void fill_rect(Rect r, Color color, float radius, double scale, float opacity)
{
    Node box = {.kind = NODE_BOX, .background = color, .opacity = 1, .scale = 1,
                .radius = {radius, radius, radius, radius}};
    draw_shape(&box, r, scale, opacity);
}

/* An Input: the selection, the text (or its placeholder) moved left by
   scroll_x, and the cursor while focused, cut to its box. */
#define DOT "\u2022"
#define DOT_BYTES (sizeof DOT - 1)

char *render_mask(const char *text)
{
    size_t count = 0;
    for (const char *at = text; *at; ++at)
        count += ((unsigned char)*at & 0xc0) != 0x80;
    char *masked = malloc(count * DOT_BYTES + 1);
    if (!masked)
        return NULL;
    for (size_t i = 0; i < count; ++i)
        memcpy(masked + i * DOT_BYTES, DOT, DOT_BYTES);
    masked[count * DOT_BYTES] = '\0';
    return masked;
}

size_t render_mask_offset(const char *text, size_t offset)
{
    size_t count = 0;
    for (size_t i = 0; i < offset && text[i]; ++i)
        count += ((unsigned char)text[i] & 0xc0) != 0x80;
    return count * DOT_BYTES;
}

size_t render_unmask_offset(const char *text, size_t masked)
{
    size_t want = masked / DOT_BYTES, count = 0, i = 0;
    for (; text[i]; ++i) {
        if (((unsigned char)text[i] & 0xc0) != 0x80) {
            if (count == want)
                return i;
            ++count;
        }
    }
    return i;
}

static void draw_input(const Node *node, Rect r, double scale, float opacity)
{
    const char *real = node->text ? node->text : "";
    char *masked = node->secret ? render_mask(real) : NULL;
    const char *text = masked ? masked : real;
    size_t text_cursor = masked ? render_mask_offset(real, node->text_cursor) : node->text_cursor;
    size_t text_anchor = masked ? render_mask_offset(real, node->text_anchor) : node->text_anchor;
    float shift = (float)(node->scroll_x * scale);
    float line = (float)(node->size * scale * 1.25);
    float top = (float)round(r.y + (r.h - line) / 2);
    size_t start = text_cursor < text_anchor ? text_cursor : text_anchor;
    size_t end = text_cursor < text_anchor ? text_anchor : text_cursor;
    if (node->focused && end > start && end <= strlen(text)) {
        float x0 = (float)(render_text_width(node->font, node->size, scale, text, start) * scale);
        float x1 = (float)(render_text_width(node->font, node->size, scale, text, end) * scale);
        fill_rect((Rect){r.x - shift + x0, top, x1 - x0, line}, node->selection_color, 0, scale, opacity);
    }
    Node shown = *node;
    shown.kind = NODE_TEXT;
    shown.text = text;
    if (!text[0]) {
        shown.text = node->placeholder ? node->placeholder : "";
        shown.color = node->placeholder_color;
    }
    Rect at = r;
    at.x -= shown.text == text ? shift : 0;
    draw_text(&shown, at, scale, opacity);
    if (node->focused) {
        size_t cursor = text_cursor <= strlen(text) ? text_cursor : strlen(text);
        float x = (float)(render_text_width(node->font, node->size, scale, text, cursor) * scale);
        float width = (float)fmax(1, round(2 * scale));
        fill_rect((Rect){(float)round(r.x - shift + x - width / 2), top, width, line}, node->cursor_color,
                  (float)(1 / scale), scale, opacity);
    }
    free(masked);
}

/* A Scroll's thumb, while its content is taller than it. */
static void draw_scrollbar(const Node *node, Rect r, double scale, float opacity)
{
    float content = node->content_h, h = node->h;
    if (node->scrollbar.a <= 0 || content <= h + 0.5f || h <= 0)
        return;
    float thumb = fmaxf(24, h * h / content), travel = h - thumb;
    float at = travel * node->scroll_y / (content - h);
    float width = (float)(4 * scale), inset = (float)(3 * scale);
    Rect bar = {r.x + r.w - width - inset, r.y + (float)((at + 3) * scale), width,
                (float)((thumb - 6) * scale)};
    fill_rect(bar, node->scrollbar, 2, scale, opacity);
}

/* Where an image's texture is sampled to fit r, as fit says; and the box
   it's drawn in. */
static struct {
    double x, y, width, height;
} screen;

void render_set_screen(double x, double y, double width, double height)
{
    screen.x = x, screen.y = y, screen.width = width, screen.height = height;
}

static void fit_uv(enum fit fit, float iw, float ih, Rect r, double scale, Rect *box, float uv[4])
{
    *box = r;
    uv[0] = uv[1] = 0, uv[2] = uv[3] = 1;
    if (fit == FIT_SCREEN && screen.width > 0 && screen.height > 0) {
        /* The image covers the output; r shows what's behind it. */
        double s = fmax(screen.width / iw, screen.height / ih);
        double dw = iw * s, dh = ih * s;
        double ox = (screen.width - dw) / 2, oy = (screen.height - dh) / 2;
        double lx = screen.x + r.x / scale, ly = screen.y + r.y / scale;
        uv[0] = (float)((lx - ox) / dw), uv[1] = (float)((ly - oy) / dh);
        uv[2] = (float)((lx + r.w / scale - ox) / dw), uv[3] = (float)((ly + r.h / scale - oy) / dh);
        return;
    }
    if (fit == FIT_SCREEN)
        fit = FIT_COVER;
    if (fit == FIT_CONTAIN) {
        float s = fminf(r.w / iw, r.h / ih);
        box->w = (float)round(iw * s), box->h = (float)round(ih * s);
        box->x = (float)round(r.x + (r.w - box->w) / 2), box->y = (float)round(r.y + (r.h - box->h) / 2);
    } else if (fit == FIT_COVER) {
        float s = fmaxf(r.w / iw, r.h / ih);
        float cut_x = (1 - r.w / (iw * s)) / 2, cut_y = (1 - r.h / (ih * s)) / 2;
        uv[0] = cut_x, uv[1] = cut_y, uv[2] = 1 - cut_x, uv[3] = 1 - cut_y;
    } else if (fit == FIT_CENTER) {
        box->w = iw, box->h = ih;
        box->x = (float)round(r.x + (r.w - iw) / 2), box->y = (float)round(r.y + (r.h - ih) / 2);
    }
}

/* Sand's grains, at most: about a 640 by 400 grid, twice for bloom's and
   drift's two pictures. */
#define SAND_CELLS 262144

static bool sand_ready(void)
{
    if (gl.sand || gl.sand_tried)
        return gl.sand != 0;
    gl.sand_tried = true;
    GLint units = 0;
    glGetIntegerv(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS, &units);
    gl.vertex_maps = units > 0;
    const char *const vertex_parts[] = {gl.vertex_maps ? "#define SAND_MAP 1\n" : "\n", sand_vertex_head, fragment_noise,
                                        sand_common, sand_vertex_shapes, sand_vertex_more1, sand_vertex_more2,
                                        sand_vertex_main};
    const char *const fragment_parts[] = {sand_fragment};
    GLuint vertex = shader(GL_VERTEX_SHADER, vertex_parts, (int)(sizeof vertex_parts / sizeof *vertex_parts));
    GLuint fragment = shader(GL_FRAGMENT_SHADER, fragment_parts, 1);
    if (!vertex || !fragment) {
        if (vertex)
            glDeleteShader(vertex);
        if (fragment)
            glDeleteShader(fragment);
        return false;
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        fprintf(stderr, "callia-picker: the sand program won't link: sand plays without grains\n");
        glDeleteProgram(program);
        return false;
    }
    gl.sand = program;
    gl.s_id = glGetAttribLocation(program, "a_id");
#define UNIFORM(field, name) gl.field = glGetUniformLocation(program, name)
    UNIFORM(s_grid, "u_grid");
    UNIFORM(s_count, "u_count");
    UNIFORM(s_rect, "u_rect");
    UNIFORM(s_view, "u_view");
    UNIFORM(s_mx, "u_mx");
    UNIFORM(s_my, "u_my");
    UNIFORM(s_mw, "u_mw");
    UNIFORM(s_progress, "u_progress");
    UNIFORM(s_kind, "u_kind");
    UNIFORM(s_grain, "u_grain");
    UNIFORM(s_new_uv, "u_new_uv");
    UNIFORM(s_old_uv, "u_old_uv");
    UNIFORM(s_radius, "u_radius");
    UNIFORM(s_opacity, "u_opacity");
    UNIFORM(s_focus, "u_focus");
    UNIFORM(s_mapg, "u_mapg");
#undef UNIFORM
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "u_texture"), 0);
    glUniform1i(glGetUniformLocation(program, "u_old"), 1);
    if (gl.vertex_maps)
        glUniform1i(glGetUniformLocation(program, "u_map"), 2);
    float *ids = malloc(sizeof *ids * SAND_CELLS * 2);
    if (ids) {
        for (int i = 0; i < SAND_CELLS * 2; ++i)
            ids[i] = (float)i;
        glGenBuffers(1, &gl.sand_ids);
        glBindBuffer(GL_ARRAY_BUFFER, gl.sand_ids);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof *ids * SAND_CELLS * 2), ids, GL_STATIC_DRAW);
        free(ids);
    }
    glUseProgram(gl.program);
    glBindBuffer(GL_ARRAY_BUFFER, gl.quad);
    if (!ids) {
        glDeleteProgram(program);
        gl.sand = 0;
        return false;
    }
    return true;
}

/* The grid of sand's cells over r: cells about 3 pixels at 1080 lines,
   fewer when there'd be too many. */
static void sand_grid(Rect r, float *grain, float *gw, float *gh)
{
    float size = fmaxf(2, roundf(r.h / 360));
    while (ceilf(r.w / size) * ceilf(r.h / size) > SAND_CELLS)
        size += 1;
    *grain = size, *gw = ceilf(r.w / size), *gh = ceilf(r.h / size);
}

/* The grains, over the base just drawn; then the main program again. */
static void draw_sand(const Node *node, Rect r, const float uv[4], const float old_uv[4], double scale,
                      float opacity, float grain, float gw, float gh, const float focus[3], bool mapg)
{
    if (!sand_ready())
        return;
    float count = gw * gh;
    /* Bloom, drift, hourglass and gather: the new picture's grains too. */
    bool both = node->transition >= 21 && node->transition <= 24;
    bool shards = node->transition == 25;
    glUseProgram(gl.sand);
    glUniform2f(gl.s_grid, gw, gh);
    glUniform1f(gl.s_count, count);
    glUniform4f(gl.s_rect, r.x, r.y, r.w, r.h);
    glUniform2f(gl.s_view, (float)gl.view_width, (float)gl.view_height);
    glUniform3f(gl.s_mx, gl.matrix[0], gl.matrix[1], gl.matrix[2]);
    glUniform3f(gl.s_my, gl.matrix[3], gl.matrix[4], gl.matrix[5]);
    glUniform3f(gl.s_mw, gl.matrix[6], gl.matrix[7], gl.matrix[8]);
    glUniform1f(gl.s_progress, node->progress);
    glUniform1f(gl.s_kind, (float)node->transition);
    glUniform1f(gl.s_grain, grain);
    glUniform4f(gl.s_new_uv, uv[0], uv[1], uv[2], uv[3]);
    glUniform4f(gl.s_old_uv, old_uv[0], old_uv[1], old_uv[2], old_uv[3]);
    glUniform4f(gl.s_radius, (float)(node->radius[0] * scale), (float)(node->radius[1] * scale),
                (float)(node->radius[2] * scale), (float)(node->radius[3] * scale));
    glUniform1f(gl.s_opacity, opacity);
    glUniform3f(gl.s_focus, focus[0], focus[1], focus[2]);
    glUniform1f(gl.s_mapg, mapg ? 1 : 0);
    glBindBuffer(GL_ARRAY_BUFFER, gl.sand_ids);
    if (gl.s_id != gl.a_corner)
        glDisableVertexAttribArray((GLuint)gl.a_corner);
    glEnableVertexAttribArray((GLuint)gl.s_id);
    glVertexAttribPointer((GLuint)gl.s_id, 1, GL_FLOAT, GL_FALSE, 0, NULL);
    if (shards) /* Two triangles a cell. */
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(count * 6));
    else
        glDrawArrays(GL_POINTS, 0, (GLsizei)(both ? count * 2 : count));
    if (gl.s_id != gl.a_corner)
        glDisableVertexAttribArray((GLuint)gl.s_id);
    glUseProgram(gl.program);
    glBindBuffer(GL_ARRAY_BUFFER, gl.quad);
    glEnableVertexAttribArray((GLuint)gl.a_corner);
    glVertexAttribPointer((GLuint)gl.a_corner, 2, GL_FLOAT, GL_FALSE, 0, NULL);
}

/* The transition, for images that fill r (cover or fill). False when it
   can't be drawn: the plain image is drawn instead. */
static bool draw_transition(const Node *node, struct image_entry *entry, GLuint texture, Rect r, double scale,
                            float opacity)
{
    /* Ink draws by the map; the others use it (the subject) when there is one. */
    if (!node->previous || (!node->map && node->transition == 0) || node->progress >= 1 ||
        (node->fit != FIT_COVER && node->fit != FIT_FILL && node->fit != FIT_SCREEN))
        return false;
    struct image_entry *old = image_get(node->previous), *map = node->map ? image_get(node->map) : NULL;
    bool mapped = map && !map->failed;
    if (!old || old->failed || (!mapped && node->transition == 0))
        return false;
    GLuint old_texture = image_texture(old), map_texture = mapped ? image_texture(map) : texture;
    if (!old_texture || !map_texture)
        return false;
    Rect box;
    float uv[4], old_uv[4];
    fit_uv(node->fit, (float)entry->width, (float)entry->height, r, scale, &box, uv);
    fit_uv(node->fit, (float)old->width, (float)old->height, r, scale, &box, old_uv);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, old_texture);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, map_texture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform1f(gl.u_mode, 5);
    shape_uniforms(node);
    glUniform4f(gl.u_new_uv, uv[0], uv[1], uv[2], uv[3]);
    glUniform4f(gl.u_old_uv, old_uv[0], old_uv[1], old_uv[2], old_uv[3]);
    glUniform1f(gl.u_progress, node->progress);
    glUniform1f(gl.u_kind, mapped || node->transition == 0 ? (float)node->transition : -(float)node->transition);
    glUniform4f(gl.u_radius, (float)(node->radius[0] * scale), (float)(node->radius[1] * scale),
                (float)(node->radius[2] * scale), (float)(node->radius[3] * scale));
    glUniform1f(gl.u_opacity, opacity);
    /* Where the subject is, in the new picture's place over r. */
    float focus[3] = {0.5f, 0.5f, 0.22f};
    if (mapped && map->has_focus && uv[2] > uv[0] && uv[3] > uv[1]) {
        focus[0] = (map->focus[0] - uv[0]) / (uv[2] - uv[0]);
        focus[1] = (map->focus[1] - uv[1]) / (uv[3] - uv[1]);
        focus[2] = map->focus[2] / (uv[3] - uv[1]);
    }
    bool sand = node->transition >= 17 && node->transition <= 25;
    if (sand)
        sand_ready(); /* First: whether the grains can read the map decides gather's base. */
    bool mapg = mapped && gl.vertex_maps;
    glUniform3f(gl.u_focus, focus[0], focus[1], focus[2]);
    glUniform1f(gl.u_mapg, mapg ? 1 : 0);
    float grain = 0, gw = 1, gh = 1;
    if (node->transition == 25) /* Shards: a grid of cells about a ninth of the height. */
        grain = 1, gh = 9, gw = fmaxf(1, roundf(9 * r.w / fmaxf(r.h, 1)));
    else if (sand)
        sand_grid(r, &grain, &gw, &gh);
    glUniform2f(gl.u_grid, gw, gh);
    quad(r, r, uv);
    if (sand)
        draw_sand(node, r, uv, old_uv, scale, opacity, grain, gw, gh, focus, mapg);
    return true;
}

static void draw_image(const Node *node, Rect r, double scale, float opacity)
{
    struct image_entry *entry = image_get(node->image);
    if (!entry || entry->failed || r.w <= 0 || r.h <= 0)
        return;
    GLuint texture = image_texture(entry);
    if (!texture)
        return;
    if (draw_transition(node, entry, texture, r, scale, opacity))
        return;
    Rect box;
    float uv[4];
    fit_uv(node->fit, (float)entry->width, (float)entry->height, r, scale, &box, uv);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform1f(gl.u_mode, 2);
    shape_uniforms(node);
    glUniform4f(gl.u_radius, (float)(node->radius[0] * scale), (float)(node->radius[1] * scale),
                (float)(node->radius[2] * scale), (float)(node->radius[3] * scale));
    glUniform1f(gl.u_opacity, opacity);
    quad(box, box, uv);
}

/* The box around r once transformed, in buffer pixels. */
static void transformed_bounds(const Matrix *matrix, Rect r, float out[4])
{
    float xs[4] = {r.x, r.x + r.w, r.x, r.x + r.w}, ys[4] = {r.y, r.y, r.y + r.h, r.y + r.h};
    out[0] = out[1] = INFINITY, out[2] = out[3] = -INFINITY;
    for (int i = 0; i < 4; ++i) {
        float w = matrix->m[6] * xs[i] + matrix->m[7] * ys[i] + matrix->m[8];
        if (w <= 1e-4f) { /* Behind the eye: no useful box. */
            out[0] = out[1] = -INFINITY, out[2] = out[3] = INFINITY;
            return;
        }
        float x = (matrix->m[0] * xs[i] + matrix->m[1] * ys[i] + matrix->m[2]) / w;
        float y = (matrix->m[3] * xs[i] + matrix->m[4] * ys[i] + matrix->m[5]) / w;
        out[0] = fminf(out[0], x), out[1] = fminf(out[1], y);
        out[2] = fmaxf(out[2], x), out[3] = fmaxf(out[3], y);
    }
}

static void push_shaped(struct draw *draw, struct shaped_clip clip)
{
    if (draw->shaped_count == MAX_SHAPED_CLIPS) {
        /* The outermost falls back to the scissor alone. */
        memmove(draw->shaped, draw->shaped + 1, (MAX_SHAPED_CLIPS - 1) * sizeof *draw->shaped);
        --draw->shaped_count;
    }
    draw->shaped[draw->shaped_count++] = clip;
    set_clips(draw);
}

/* An Arc: its track, the whole ring, then the part from..to. */
/* A wave's phase now: it travels wave_speed waves a second. */
static float wave_phase(const Node *node)
{
    if (node->wave_speed == 0)
        return 0;
    return (float)fmod(now_seconds() * node->wave_speed, 1.0) * -6.2831853f;
}

static void draw_wave(const Node *node, Rect r, double scale, float opacity)
{
    float thickness = (float)(node->thickness * scale);
    if (thickness <= 0)
        return;
    glUniform1f(gl.u_mode, 6);
    glUniform1f(gl.u_opacity, 1);
    glUniform4f(gl.u_radius, node->progress * r.w, 0, 0, thickness);
    glUniform3f(gl.u_wave, (float)(node->amplitude * scale), (float)(node->wavelength * scale), wave_phase(node));
    premultiplied(gl.u_fill, node->color, opacity);
    premultiplied(gl.u_border_color, node->track, opacity);
    shape_uniforms(NULL);
    quad(r, r, no_uv);
}

static void draw_arc(const Node *node, Rect r, double scale, float opacity)
{
    float thickness = (float)(node->thickness * scale);
    if (thickness <= 0)
        return;
    glUniform1f(gl.u_mode, 4);
    glUniform1f(gl.u_opacity, 1);
    glUniform3f(gl.u_wave, 0, 0, 0); /* The track is flat, on the wave's middle. */
    float inset = (float)(node->amplitude * scale);
    if (node->track.a > 0) {
        glUniform4f(gl.u_radius, 0, 1, thickness, inset);
        premultiplied(gl.u_fill, node->track, opacity);
        quad(r, r, no_uv);
    }
    float from = node->arc_from, to = node->arc_to;
    if (to < from) {
        float t = from;
        from = to, to = t;
    }
    if (to - from <= 0 || node->color.a <= 0)
        return;
    glUniform3f(gl.u_wave, (float)(node->amplitude * scale), floorf(node->wavelength + 0.5f), wave_phase(node));
    glUniform4f(gl.u_radius, from, to, thickness, inset);
    premultiplied(gl.u_fill, node->color, opacity);
    quad(r, r, no_uv);
}

static Color ring_color = {0.5f, 0.6f, 1, 1};

void render_ring_color(Color color)
{
    ring_color = color;
}

/* Tab's focus: a ring 3 pixels outside the widget, following its corners. */
static void draw_ring(const Node *node, Rect r, double scale, float opacity)
{
    float gap = (float)(3 * scale);
    Node ring = {.kind = NODE_BOX, .opacity = 1, .scale = 1, .border = 2, .border_color = ring_color};
    for (int i = 0; i < 4; ++i)
        ring.radius[i] = node->radius[i] > 0 ? node->radius[i] + 3 : 0;
    draw_shape(&ring, (Rect){r.x - gap, r.y - gap, r.w + 2 * gap, r.h + 2 * gap}, scale, opacity);
}

/* ring: selection, a ring 2 pixels outside the widget and ring wide,
   following its corners and its shape. */
static void draw_selection(const Node *node, Rect r, double scale, float opacity)
{
    if (node->ring_width <= 0 || node->ring_color.a <= 0)
        return;
    float out = 2 + node->ring_width, gap = (float)(out * scale);
    Node ring = {.kind = NODE_BOX, .opacity = 1, .scale = 1, .border = node->ring_width, .border_color = node->ring_color,
                 .shape = node->shape, .shape_from = node->shape_from, .morph = node->morph};
    for (int i = 0; i < 4; ++i)
        ring.radius[i] = node->radius[i] > 0 ? node->radius[i] + out : 0;
    draw_shape(&ring, (Rect){r.x - gap, r.y - gap, r.w + 2 * gap, r.h + 2 * gap}, scale, opacity);
}

static void draw_node(const Node *node, struct draw *draw, float opacity)
{
    opacity *= node->opacity;
    if (node->ghost_done || opacity <= 0.001f || node->w <= 0 || node->h <= 0 || node->scale <= 0)
        return;
    Rect r = snapped(node, draw->scale);
    Matrix parent = draw->matrix;
    bool parent_transformed = draw->transformed;
    Matrix local;
    if (node_matrix(node, draw->scale, local.m)) {
        draw->matrix = multiply(parent, local);
        draw->transformed = true;
        set_matrix(&draw->matrix);
    }
    /* Shaped clips this node adds, restored at the end. */
    struct shaped_clip saved_shaped[MAX_SHAPED_CLIPS];
    int saved_shaped_count = draw->shaped_count;
    /* A Scroll's fade on each edge: as far as it's scrolled past it, up to
       fade, so it comes in as the content starts to go under. */
    float fade_top = 0, fade_bottom = 0;
    if (node->kind == NODE_SCROLL && node->fade > 0 && node->clip) {
        float past = node->content_h - node->h - node->scroll_y;
        fade_top = fminf(node->fade, fmaxf(0, node->scroll_y)) * (float)draw->scale;
        fade_bottom = fminf(node->fade, fmaxf(0, past)) * (float)draw->scale;
        fade_top = fminf(fade_top, r.h / 2), fade_bottom = fminf(fade_bottom, r.h / 2);
    }
    bool fading = fade_top > 0.25f || fade_bottom > 0.25f;
    bool shaping = node->reveal < 1 || (node->clip && node->child_count > 0 &&
                                        (fading || draw->transformed || node->radius[0] > 0 || node->radius[1] > 0 ||
                                         node->radius[2] > 0 || node->radius[3] > 0));
    if (shaping)
        memcpy(saved_shaped, draw->shaped, sizeof saved_shaped);
    if (node->reveal < 1) {
        /* The circle grows from its origin to the farthest corner. */
        float ox = r.x + r.w * node->reveal_x, oy = r.y + r.h * node->reveal_y;
        float far_x = fmaxf(ox - r.x, r.x + r.w - ox), far_y = fmaxf(oy - r.y, r.y + r.h - oy);
        float reach = sqrtf(far_x * far_x + far_y * far_y);
        if (node->reveal <= 0)
            goto done;
        push_shaped(draw, (struct shaped_clip){.inverse = inverse(draw->matrix),
                                               .circle = {ox, oy, reach * node->reveal}});
    }
    float bounds[4] = {r.x, r.y, r.x + r.w, r.y + r.h};
    if (draw->transformed)
        transformed_bounds(&draw->matrix, r, bounds);
    bool shadowed = node->shadow.color.a > 0 || node->ring_width > 0;
    if (!shadowed && node->child_count == 0 &&
        (bounds[0] >= draw->clip[2] || bounds[1] >= draw->clip[3] || bounds[2] <= draw->clip[0] ||
         bounds[3] <= draw->clip[1]))
        goto done;
    draw_shadow(node, r, draw->scale, opacity);
    draw_selection(node, r, draw->scale, opacity);
    draw_shape(node, r, draw->scale, opacity);
    if (node->kind == NODE_TEXT && node_marqueeing(node)) {
        /* Cut to its box, the edges soft: the right always, the left once
           it's moving. */
        struct shaped_clip before[MAX_SHAPED_CLIPS];
        int before_count = draw->shaped_count;
        memcpy(before, draw->shaped, sizeof before);
        float edge = (float)(16 * draw->scale);
        float left = marquee_offset(node, draw->scale) > 0 ? edge : 0;
        push_shaped(draw, (struct shaped_clip){.inverse = inverse(draw->matrix), .rect = {r.x, r.y - r.h, r.w, r.h * 3},
                                               .circle = {0, 0, -1}, .fade = {0, 0, left, edge}});
        draw_text(node, r, draw->scale, opacity);
        memcpy(draw->shaped, before, sizeof before);
        draw->shaped_count = before_count;
        set_clips(draw);
    } else if (node->kind == NODE_TEXT) {
        draw_text(node, r, draw->scale, opacity);
    } else if (node->kind == NODE_IMAGE) {
        draw_image(node, r, draw->scale, opacity);
    } else if (node->kind == NODE_ARC) {
        draw_arc(node, r, draw->scale, opacity);
    } else if (node->kind == NODE_WAVE) {
        draw_wave(node, r, draw->scale, opacity);
    } else if (node->kind == NODE_INPUT) {
        int saved[4];
        memcpy(saved, draw->clip, sizeof saved);
        int box[4] = {(int)floorf(bounds[0]), (int)floorf(bounds[1]), (int)ceilf(bounds[2]), (int)ceilf(bounds[3])};
        for (int i = 0; i < 2; ++i)
            draw->clip[i] = box[i] > draw->clip[i] ? box[i] : draw->clip[i];
        for (int i = 2; i < 4; ++i)
            draw->clip[i] = box[i] < draw->clip[i] ? box[i] : draw->clip[i];
        set_scissor(draw->clip);
        draw_input(node, r, draw->scale, opacity);
        memcpy(draw->clip, saved, sizeof saved);
        set_scissor(draw->clip);
    }
    if (node->child_count == 0)
        goto done;
    int saved[4];
    memcpy(saved, draw->clip, sizeof saved);
    if (node->clip) {
        int box[4] = {(int)floorf(bounds[0]), (int)floorf(bounds[1]), (int)ceilf(bounds[2]), (int)ceilf(bounds[3])};
        for (int i = 0; i < 2; ++i)
            draw->clip[i] = box[i] > draw->clip[i] ? box[i] : draw->clip[i];
        for (int i = 2; i < 4; ++i)
            draw->clip[i] = box[i] < draw->clip[i] ? box[i] : draw->clip[i];
        set_scissor(draw->clip);
        if (shaping) {
            /* Rounded corners, or a turned box the scissor can't follow. */
            struct shaped_clip shape = {.inverse = inverse(draw->matrix), .rect = {r.x, r.y, r.w, r.h},
                                        .circle = {0, 0, -1}, .fade = {fade_top, fade_bottom, 0, 0}};
            for (int i = 0; i < 4; ++i)
                shape.radius[i] = (float)(node->radius[i] * draw->scale);
            push_shaped(draw, shape);
        }
    }
    for (int i = 0; i < node->child_count; ++i)
        draw_node(node->children[i], draw, opacity);
    if (node->kind == NODE_SCROLL) {
        if (fading && draw->shaped_count > 0) {
            /* The scrollbar itself doesn't fade. */
            memset(draw->shaped[draw->shaped_count - 1].fade, 0, sizeof draw->shaped[0].fade);
            set_clips(draw);
        }
        draw_scrollbar(node, r, draw->scale, opacity);
    }
    if (node->clip) {
        memcpy(draw->clip, saved, sizeof saved);
        set_scissor(draw->clip);
    }
done:
    if (shaping && (draw->shaped_count != saved_shaped_count ||
                    memcmp(draw->shaped, saved_shaped, sizeof saved_shaped) != 0)) {
        memcpy(draw->shaped, saved_shaped, sizeof saved_shaped);
        draw->shaped_count = saved_shaped_count;
        set_clips(draw);
    }
    if (node->ring && node->reveal > 0)
        draw_ring(node, r, draw->scale, opacity);
    if (draw->transformed != parent_transformed || memcmp(&draw->matrix, &parent, sizeof parent) != 0) {
        draw->matrix = parent;
        draw->transformed = parent_transformed;
        set_matrix(&parent);
    }
}

static void draw_tree(int width, int height, double scale, const Node *root, bool outline, Color outline_color)
{
    gl.view_width = width, gl.view_height = height;
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);
    glUseProgram(gl.program);
    glUniform2f(gl.u_view, (float)width, (float)height);
    glUniform2f(gl.u_view_f, (float)width, (float)height);
    glUniform1f(gl.u_clips, 0);
    glUniform1i(gl.u_texture, 0);
    glUniform1i(gl.u_old, 1);
    glUniform1i(gl.u_map, 2);
    glActiveTexture(GL_TEXTURE0);
    glBindBuffer(GL_ARRAY_BUFFER, gl.quad);
    glEnableVertexAttribArray((GLuint)gl.a_corner);
    glVertexAttribPointer((GLuint)gl.a_corner, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    struct draw draw = {.scale = scale, .clip = {0, 0, width, height}, .matrix = identity};
    set_matrix(&identity);
    set_scissor(draw.clip);
    if (root)
        draw_node(root, &draw, 1);
    if (outline) {
        Node edge = {.kind = NODE_BOX, .x = 0, .y = 0, .w = (float)(width / scale), .h = (float)(height / scale),
                     .border = 2, .border_color = outline_color, .opacity = 1, .scale = 1};
        draw_shape(&edge, (Rect){0, 0, (float)width, (float)height}, scale, 1);
    }
}

void render_draw(RenderTarget *target, int width, int height, double scale, const Node *root, bool outline,
                 Color outline_color)
{
    if (width != target->width || height != target->height) {
        wl_egl_window_resize(target->window, width, height, 0, 0);
        target->width = width, target->height = height;
    }
    if (!eglMakeCurrent(gl.display, target->surface, target->surface, gl.context)) {
        fprintf(stderr, "callia-picker: can't draw (EGL error 0x%04x)\n", (unsigned)eglGetError());
        return;
    }
    if (!target->interval_set) {
        /* Frames are paced by the surface's frame callbacks, not by EGL. */
        eglSwapInterval(gl.display, 0);
        target->interval_set = true;
    }
    if (!gl_ready())
        return;
    draw_tree(width, height, scale, root, outline, outline_color);
}

bool render_swap(RenderTarget *target)
{
    return eglSwapBuffers(gl.display, target->surface);
}

unsigned char *render_offscreen(int width, int height, double scale, const Node *root)
{
    if (!eglMakeCurrent(gl.display, EGL_NO_SURFACE, EGL_NO_SURFACE, gl.context)) {
        fprintf(stderr, "callia-picker: can't draw offscreen (EGL error 0x%04x)\n", (unsigned)eglGetError());
        return NULL;
    }
    if (!gl_ready())
        return NULL;
    GLuint texture, framebuffer;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    unsigned char *pixels = NULL;
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        draw_tree(width, height, scale, root, false, (Color){0});
        size_t stride = (size_t)width * 4;
        unsigned char *raw = malloc(stride * (size_t)height);
        pixels = malloc(stride * (size_t)height);
        if (raw && pixels) {
            glPixelStorei(GL_PACK_ALIGNMENT, 4);
            glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, raw);
            /* Bottom-up to top-down, and premultiplied to straight. */
            for (int y = 0; y < height; ++y) {
                const unsigned char *from = raw + (size_t)(height - 1 - y) * stride;
                unsigned char *to = pixels + (size_t)y * stride;
                for (int x = 0; x < width; ++x) {
                    unsigned a = from[4 * x + 3];
                    for (int c = 0; c < 3; ++c)
                        to[4 * x + c] = a ? (unsigned char)((from[4 * x + c] * 255u + a / 2) / a) : 0;
                    to[4 * x + 3] = (unsigned char)a;
                }
            }
        } else {
            free(pixels);
            pixels = NULL;
        }
        free(raw);
    } else {
        fprintf(stderr, "callia-picker: the offscreen framebuffer isn't complete\n");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    return pixels;
}
