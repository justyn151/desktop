/* Drawing a title bar into premultiplied ARGB pixels: the title on the
   left in desk's font, minimize, maximize (or restore) and close on the
   right, in wall's palette. The focused window's bar is tinted with the
   accent, a hovered button lit, close in the urgent colour. */
#include "livia.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define BUTTON_WIDTH 46 /* Logical pixels, as the rest. */
#define TEXT_PADDING 14
#define TEXT_SIZE 14
#define ICON_HALF 5 /* Half an icon's side. */

static DeskFont *font;
static bool font_failed;

static DeskFont *title_font(float scale)
{
    double size = TEXT_SIZE * scale;
    if (!font && !font_failed) {
        char error[256];
        if (!(font = desk_font_open("sans-serif:medium", size, error, sizeof error))) {
            fprintf(stderr, "livia: no font for title bars: %s\n", error);
            font_failed = true;
        }
    } else if (font && desk_font_size(font) != size) {
        desk_font_resize(font, size);
    }
    return font;
}

void title_finish(void)
{
    if (font)
        desk_font_close(font);
    font = NULL;
    font_failed = false;
}

/* a toward b by t, per channel. */
static uint32_t mix(uint32_t a, uint32_t b, float t)
{
    uint32_t result = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        float x = (float)((a >> shift) & 0xff), y = (float)((b >> shift) & 0xff);
        result |= (uint32_t)lroundf(x + (y - x) * t) << shift;
    }
    return result;
}

static float segment_distance(float px, float py, const float *s)
{
    float dx = s[2] - s[0], dy = s[3] - s[1], length = dx * dx + dy * dy;
    float t = length > 0 ? ((px - s[0]) * dx + (py - s[1]) * dy) / length : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float x = s[0] + t * dx - px, y = s[1] + t * dy - py;
    return sqrtf(x * x + y * y);
}

/* Anti-aliased lines HALF wide either side, in 0xRRGGBB. */
static void stroke(DeskCanvas *canvas, const float (*segments)[4], int count, float half, uint32_t rgb)
{
    float left = 1e9f, top = 1e9f, right = -1e9f, bottom = -1e9f;
    for (int i = 0; i < count; ++i) {
        left = fminf(left, fminf(segments[i][0], segments[i][2]));
        right = fmaxf(right, fmaxf(segments[i][0], segments[i][2]));
        top = fminf(top, fminf(segments[i][1], segments[i][3]));
        bottom = fmaxf(bottom, fmaxf(segments[i][1], segments[i][3]));
    }
    int x0 = (int)floorf(left - half - 1), x1 = (int)ceilf(right + half + 1);
    int y0 = (int)floorf(top - half - 1), y1 = (int)ceilf(bottom + half + 1);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            float distance = 1e9f;
            for (int i = 0; i < count; ++i)
                distance = fminf(distance, segment_distance(x + 0.5f, y + 0.5f, segments[i]));
            float coverage = half + 0.5f - distance;
            if (coverage <= 0)
                continue;
            uint32_t alpha = coverage >= 1 ? 0xff : (uint32_t)lroundf(coverage * 255);
            desk_canvas_fill(canvas, x, y, 1, 1, alpha << 24 | rgb);
        }
    }
}

static void draw_icon(DeskCanvas *canvas, enum part part, bool maximized, float cx, float cy, float scale,
                      uint32_t rgb)
{
    float s = ICON_HALF * scale, half = 0.5f * scale, gap = 2 * scale;
    float lines[6][4];
    int count = 0;
#define LINE(a, b, c, d) (lines[count][0] = (a), lines[count][1] = (b), lines[count][2] = (c), lines[count][3] = (d), ++count)
    switch (part) {
    case PART_MINIMIZE:
        LINE(cx - s, cy, cx + s, cy);
        break;
    case PART_MAXIMIZE:
        if (maximized) {
            /* Restore: a square in front of another. */
            float l = cx - s, t = cy - s + gap, r = cx + s - gap, b = cy + s;
            LINE(l, t, r, t), LINE(r, t, r, b), LINE(r, b, l, b), LINE(l, b, l, t);
            LINE(l + gap, cy - s, cx + s, cy - s), LINE(cx + s, cy - s, cx + s, b - gap);
        } else {
            float l = cx - s, t = cy - s, r = cx + s, b = cy + s;
            LINE(l, t, r, t), LINE(r, t, r, b), LINE(r, b, l, b), LINE(l, b, l, t);
        }
        break;
    case PART_CLOSE:
        LINE(cx - s, cy - s, cx + s, cy + s);
        LINE(cx - s, cy + s, cx + s, cy - s);
        break;
    default:
        return;
    }
#undef LINE
    stroke(canvas, (const float(*)[4])lines, count, half, rgb);
}

void title_draw(uint32_t *pixels, int width, int height, float scale, const struct title_look *look)
{
    const uint32_t *rgb = look->palette->rgb;
    DeskCanvas canvas = desk_canvas(pixels, width, height);
    uint32_t background = look->focused ? mix(rgb[DESK_BACKGROUND], rgb[DESK_ACCENT], 0.14f) : rgb[DESK_BACKGROUND];
    uint32_t ink = look->focused ? rgb[DESK_FOREGROUND] : rgb[DESK_MUTED];
    desk_canvas_fill(&canvas, 0, 0, width, height, 0xff000000 | background);

    /* The buttons, from the right: close, maximize, minimize. */
    int button = (int)lroundf(BUTTON_WIDTH * scale);
    static const enum part buttons[] = {PART_CLOSE, PART_MAXIMIZE, PART_MINIMIZE};
    int buttons_left = width;
    for (int i = 0; i < 3 && buttons_left - button >= 0; ++i) {
        int x = width - (i + 1) * button;
        uint32_t icon = ink;
        if (look->hover == buttons[i]) {
            if (buttons[i] == PART_CLOSE) {
                desk_canvas_fill(&canvas, x, 0, button, height, 0xff000000 | rgb[DESK_URGENT]);
                icon = 0xffffff;
            } else {
                desk_canvas_fill(&canvas, x, 0, button, height, 0x1f000000 | rgb[DESK_FOREGROUND]);
            }
        }
        draw_icon(&canvas, buttons[i], look->maximized, floorf(x + button / 2.0f) + 0.5f,
                  floorf(height / 2.0f) + 0.5f, scale, icon);
        buttons_left = x;
    }

    /* The title, cut with an ellipsis when it doesn't fit. */
    DeskFont *title = look->text && *look->text ? title_font(scale) : NULL;
    if (!title)
        return;
    int x = (int)lroundf(TEXT_PADDING * scale), room = buttons_left - x - (int)lroundf(8 * scale);
    if (room <= 0)
        return;
    DeskFontMetrics metrics = desk_font_metrics(title);
    int baseline = (height + metrics.ascent - metrics.descent) / 2;
    size_t length = strlen(look->text);
    desk_canvas_clip(&canvas, 0, 0, buttons_left, height);
    if (desk_text_width(title, look->text, length) <= room) {
        desk_text_draw(title, &canvas, x, baseline, look->text, length, 0xff000000 | ink);
        return;
    }
    static const char ellipsis[] = "\xe2\x80\xa6";
    int ellipsis_width = desk_text_width(title, ellipsis, sizeof ellipsis - 1);
    size_t fit = room > ellipsis_width ? desk_text_fit(title, look->text, length, room - ellipsis_width) : 0;
    x = desk_text_draw(title, &canvas, x, baseline, look->text, fit, 0xff000000 | ink);
    desk_text_draw(title, &canvas, x, baseline, ellipsis, sizeof ellipsis - 1, 0xff000000 | ink);
}

/* Which button is at x, of a bar width wide; PART_TITLE elsewhere. */
enum part title_part(int width, double x)
{
    for (int i = 0; i < 3; ++i) {
        if (x >= width - (i + 1) * BUTTON_WIDTH && x < width - i * BUTTON_WIDTH && width - (i + 1) * BUTTON_WIDTH >= 0)
            return i == 0 ? PART_CLOSE : i == 1 ? PART_MAXIMIZE : PART_MINIMIZE;
    }
    return PART_TITLE;
}
