#define _GNU_SOURCE
#include "notify.h"

#include "desk.h"
#include "cursor-shape-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>

static const unsigned char default_config[] = {
#include "default-config.h"
};

/* Config */

enum { CORNER_TOP_LEFT, CORNER_TOP_RIGHT, CORNER_BOTTOM_LEFT, CORNER_BOTTOM_RIGHT };
enum { OSD_AT_TOP, OSD_AT_CENTER, OSD_AT_BOTTOM };

static const char *const corner_names[] = {"top-left", "top-right", "bottom-left", "bottom-right"};
static const char *const osd_position_names[] = {"top", "center", "bottom"};

struct config {
    int corner, width, margin, gap, max_visible, timeout, body_lines;
    int osd_position, osd_width, osd_timeout;
    char family[128];
    int font_size;
    int history_size;
    bool popups; /* false: only the OSD shows; other notifications are closed at once. */
};

static const struct config config_defaults = {
    .corner = CORNER_TOP_RIGHT,
    .width = 360,
    .margin = 12,
    .gap = 8,
    .max_visible = 5,
    .timeout = 5000,
    .body_lines = 5,
    .osd_position = OSD_AT_BOTTOM,
    .osd_width = 300,
    .osd_timeout = 1500,
    .family = "sans-serif",
    .font_size = 13,
    .history_size = 100,
    .popups = true,
};

/* Text with styles: the body's markup, or the summary as one bold run. */

enum { STYLE_BOLD = 1, STYLE_ITALIC = 2, STYLE_UNDERLINE = 4 };

struct run {
    size_t start, end;
    unsigned style;
    int link; /* Index into links, or -1. */
};

struct rich {
    char *text;
    size_t length, capacity;
    struct run *runs; /* Cover the text from 0 to length, in order. */
    size_t run_count, run_capacity;
    char **links;
    size_t link_count;
};

/* One laid-out line: bytes [start, end) of a rich text. */
struct line {
    size_t start, end;
    bool ellipsis;
};

enum { HIT_LINK, HIT_ACTION, HIT_PANEL };

/* The history panel's header buttons. */
enum { PANEL_CLOSE, PANEL_CLEAR, PANEL_DND, PANEL_BUTTONS };

/* A clickable rectangle inside a card, in buffer pixels from its corner. */
struct hit {
    int x, y, width, height;
    int kind, index;
};

struct action {
    char *key, *label;
};

/* Premultiplied ARGB. */
struct icon {
    uint32_t *pixels;
    int width, height;
};

struct note {
    uint32_t id;
    char *app;
    struct rich summary, body;
    struct action buttons[MAX_BUTTONS];
    size_t button_count;
    bool has_default;
    int urgency;
    int32_t timeout; /* As sent: -1 the server's, 0 never, else ms. */
    bool resident, transient;
    time_t received;
    bool unread;        /* In history, not yet seen in the panel. */
    bool closed_sent;   /* NotificationClosed already went out (dismissed): its actions are gone. */
    struct icon image;  /* From image-data or a file; pixels NULL otherwise. */
    uint32_t glyph;     /* A named icon's Nerd Font glyph, or 0. */
    uint32_t letter;    /* Without an image or a glyph, a named icon draws this letter. */

    bool shown;
    uint64_t seq;       /* Shown order; the highest is on top. */
    bool timed;         /* Expires at all. */
    int64_t deadline;   /* Monotonic ms, while not paused. */
    int64_t remaining;  /* While paused. */

    /* Layout at its surface's scale, in buffer pixels: on the stack while a
       card, on the panel while in history. */
    int y, height;
    struct line summary_lines[SUMMARY_LINES], body_lines[MAX_BODY_LINES];
    int summary_line_count, body_line_count;
    struct icon scaled; /* image at the icon size. */
    struct hit *hits;
    size_t hit_count, hit_capacity;
};

/* The level popup: one at a time, replaced in place by its tag. */
struct osd {
    bool active;
    uint32_t id;
    char tag[MAX_TAG];
    int value;          /* Percent; the bar stops at 100. */
    bool muted;
    uint32_t glyph;
    int64_t deadline;
};

/* Fonts by style (bold | italic), the app name's and the icon glyphs'. */
enum { FONT_SMALL = 4, FONT_ICON, FONT_COUNT };

struct notify {
    sd_bus *bus;
    struct wl_display *display;
    struct wl_registry *registry;
    DeskGlobals globals;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct wl_surface *keyboard_focus;
    struct wp_cursor_shape_manager_v1 *cursor_manager;
    struct wp_cursor_shape_device_v1 *cursor;

    DeskWindow stack;
    bool stack_open, stack_closed;
    DeskWindow osd_window;
    bool osd_open, osd_closed;
    struct osd osd;
    DeskWindow panel;
    bool panel_open, panel_closed;
    double panel_scroll;          /* Logical pixels down the list. */
    int panel_list_top;           /* Buffer pixels: where the list starts below the header. */
    struct hit panel_hits[PANEL_BUTTONS];
    uint32_t last_fraction;
    int last_buffer_scale;

    DeskFont *fonts[FONT_COUNT];
    double font_scale;

    DeskPalette palette;
    char *palette_path;
    DeskWatch palette_watch;

    struct config config;
    char *config_path;
    DeskWatch config_watch;
    char *state_path;
    bool dnd;

    struct note **notes; /* In arrival order. */
    size_t count, capacity;
    struct note **history; /* Oldest first. */
    size_t history_count, history_capacity;
    uint32_t unread;
    uint32_t next_id;
    uint64_t next_seq;

    int timer_fd, signal_fd;

    bool pointer_in, paused; /* pointer_in: on the stack. */
    bool pointer_panel;
    uint32_t pointer_serial;
    double pointer_x, pointer_y; /* Logical, on the stack. */
    uint32_t cursor_shape;
    uint32_t hover_id;
    int hover_kind, hover_index; /* hover_index -1: the card itself. */
    int hover_panel;             /* A header button under the pointer, or -1. */
    uint32_t press_id, press_button;
    int press_kind, press_index;

    DeskApps apps;
    bool apps_loaded;

    bool quit;
    int exit_status;
};

static void stack_update(struct notify *n);
static void timer_arm(struct notify *n);
static void osd_update(struct notify *n);
static void panel_redraw(struct notify *n);
static void unread_sync(struct notify *n);

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void *grow(void *array, size_t *capacity, size_t needed, size_t size)
{
    if (needed <= *capacity)
        return array;
    size_t next = *capacity ? *capacity * 2 : 8;
    while (next < needed)
        next *= 2;
    void *larger = reallocarray(array, next, size);
    if (larger)
        *capacity = next;
    return larger;
}

/* Strings from the bus */

/* A copy of text cut to at most cap bytes on a character boundary, with
   control characters other than newlines (in text that may keep them)
   turned into spaces and carriage returns dropped. sd-bus has already
   checked that it's UTF-8. */
static char *clean(const char *text, size_t cap, bool newlines)
{
    size_t length = strlen(text);
    if (length > cap) {
        length = cap;
        while (length > 0 && ((unsigned char)text[length] & 0xc0) == 0x80)
            --length;
    }
    char *copy = malloc(length + 1);
    if (!copy)
        return NULL;
    size_t out = 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\r')
            continue;
        if (c == '\n' && newlines)
            copy[out++] = '\n';
        else if (c < 0x20 || c == 0x7f)
            copy[out++] = ' ';
        else
            copy[out++] = (char)c;
    }
    copy[out] = '\0';
    return copy;
}

/* Rich text */

static bool rich_append(struct rich *rich, const char *text, size_t length, unsigned style, int link)
{
    if (!length)
        return true;
    char *larger = grow(rich->text, &rich->capacity, rich->length + length + 1, 1);
    if (!larger)
        return false;
    rich->text = larger;
    struct run *last = rich->run_count ? &rich->runs[rich->run_count - 1] : NULL;
    if (!last || last->style != style || last->link != link) {
        struct run *runs = grow(rich->runs, &rich->run_capacity, rich->run_count + 1, sizeof *runs);
        if (!runs)
            return false;
        rich->runs = runs;
        rich->runs[rich->run_count++] = (struct run){rich->length, rich->length, style, link};
        last = &rich->runs[rich->run_count - 1];
    }
    memcpy(rich->text + rich->length, text, length);
    rich->length += length;
    rich->text[rich->length] = '\0';
    last->end = rich->length;
    return true;
}

static void rich_free(struct rich *rich)
{
    free(rich->text);
    free(rich->runs);
    for (size_t i = 0; i < rich->link_count; ++i)
        free(rich->links[i]);
    free(rich->links);
    *rich = (struct rich){0};
}

static void put_utf8(char *out, size_t *length, uint32_t code)
{
    if (code == 0 || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
        code = 0xfffd;
    if (code < 0x80) {
        out[(*length)++] = (char)code;
    } else if (code < 0x800) {
        out[(*length)++] = (char)(0xc0 | code >> 6);
        out[(*length)++] = (char)(0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
        out[(*length)++] = (char)(0xe0 | code >> 12);
        out[(*length)++] = (char)(0x80 | (code >> 6 & 0x3f));
        out[(*length)++] = (char)(0x80 | (code & 0x3f));
    } else {
        out[(*length)++] = (char)(0xf0 | code >> 18);
        out[(*length)++] = (char)(0x80 | (code >> 12 & 0x3f));
        out[(*length)++] = (char)(0x80 | (code >> 6 & 0x3f));
        out[(*length)++] = (char)(0x80 | (code & 0x3f));
    }
}

/* An entity at text (which starts with '&'): its UTF-8 in out (at least 4
   bytes) and how many input bytes it took, or 0 when it isn't one. */
static size_t entity(const char *text, char *out, size_t *out_length)
{
    static const struct {
        const char *name;
        char value;
    } named[] = {{"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'}, {"apos;", '\''}, {"nbsp;", ' '}};
    *out_length = 0;
    for (size_t i = 0; i < sizeof named / sizeof *named; ++i) {
        size_t length = strlen(named[i].name);
        if (strncmp(text + 1, named[i].name, length) == 0) {
            out[(*out_length)++] = named[i].value;
            return length + 1;
        }
    }
    if (text[1] != '#')
        return 0;
    const char *p = text + 2;
    int base = 10;
    if (*p == 'x' || *p == 'X')
        base = 16, ++p;
    uint32_t code = 0;
    const char *digits = p;
    while (p - digits < 8 && (base == 16 ? isxdigit((unsigned char)*p) : isdigit((unsigned char)*p))) {
        int digit = isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10);
        code = code * (uint32_t)base + (uint32_t)digit;
        ++p;
    }
    if (p == digits || *p != ';')
        return 0;
    if (code < 0x20 && code != '\n')
        code = ' ';
    put_utf8(out, out_length, code);
    return (size_t)(p + 1 - text);
}

/* Decode entities in a short attribute value. */
static char *decode_entities(const char *text, size_t length)
{
    char *out = malloc(length * 4 + 1);
    if (!out)
        return NULL;
    size_t o = 0;
    for (size_t i = 0; i < length;) {
        char buffer[4];
        size_t produced, taken = text[i] == '&' ? entity(text + i, buffer, &produced) : 0;
        if (taken && i + taken <= length) {
            memcpy(out + o, buffer, produced);
            o += produced;
            i += taken;
        } else {
            out[o++] = text[i++];
        }
    }
    out[o] = '\0';
    return out;
}

/* The href of an <a ...> tag's attributes, or NULL. */
static char *tag_href(const char *attributes, size_t length)
{
    for (size_t i = 0; i + 4 <= length; ++i) {
        if (strncasecmp(attributes + i, "href", 4) != 0 || (i > 0 && !isspace((unsigned char)attributes[i - 1])))
            continue;
        size_t p = i + 4;
        while (p < length && isspace((unsigned char)attributes[p]))
            ++p;
        if (p >= length || attributes[p] != '=')
            continue;
        ++p;
        while (p < length && isspace((unsigned char)attributes[p]))
            ++p;
        size_t start, end;
        if (p < length && (attributes[p] == '"' || attributes[p] == '\'')) {
            char quote = attributes[p];
            start = ++p;
            while (p < length && attributes[p] != quote)
                ++p;
            end = p;
        } else {
            start = p;
            while (p < length && !isspace((unsigned char)attributes[p]) && attributes[p] != '/')
                ++p;
            end = p;
        }
        return decode_entities(attributes + start, end - start);
    }
    return NULL;
}

/* Only these open: a file: link could start a program. */
static bool link_allowed(const char *url)
{
    return strncasecmp(url, "http://", 7) == 0 || strncasecmp(url, "https://", 8) == 0 ||
           strncasecmp(url, "mailto:", 7) == 0;
}

/* Parse the body's markup: <b>, <i>, <u>, <a href>, <br> and entities.
   Other tags are dropped with their text kept; a '<' or '&' that doesn't
   start a tag or an entity is text. Return false when memory runs out. */
static bool parse_markup(struct rich *rich, const char *text)
{
    int bold = 0, italic = 0, underline = 0, link = -1;
    size_t i = 0, plain = 0;
#define STYLE() ((bold ? STYLE_BOLD : 0) | (italic ? STYLE_ITALIC : 0) | (underline ? STYLE_UNDERLINE : 0))
#define FLUSH()                                                                                                   \
    do {                                                                                                          \
        if (i > plain && !rich_append(rich, text + plain, i - plain, STYLE(), link))                              \
            return false;                                                                                         \
    } while (0)
    while (text[i]) {
        if (text[i] == '&') {
            char buffer[4];
            size_t produced, taken = entity(text + i, buffer, &produced);
            if (taken) {
                FLUSH();
                if (!rich_append(rich, buffer, produced, STYLE(), link))
                    return false;
                i += taken;
                plain = i;
                continue;
            }
            ++i;
            continue;
        }
        if (text[i] != '<') {
            ++i;
            continue;
        }
        size_t p = i + 1;
        bool closing = text[p] == '/';
        if (closing)
            ++p;
        size_t name_start = p;
        while (isalpha((unsigned char)text[p]) && p - name_start < 16)
            ++p;
        size_t name_length = p - name_start;
        size_t end = p;
        while (text[end] && text[end] != '>' && text[end] != '<' && end - i < 2048)
            ++end;
        if (!name_length || text[end] != '>' ||
            !(text[p] == '>' || text[p] == '/' || isspace((unsigned char)text[p]))) {
            ++i; /* Not a tag: a literal '<'. */
            continue;
        }
        FLUSH();
        const char *name = text + name_start;
#define IS(tag) (name_length == strlen(tag) && strncasecmp(name, tag, name_length) == 0)
        int delta = closing ? -1 : 1;
        if (IS("b") || IS("strong"))
            bold = bold + delta < 0 ? 0 : bold + delta;
        else if (IS("i") || IS("em"))
            italic = italic + delta < 0 ? 0 : italic + delta;
        else if (IS("u"))
            underline = underline + delta < 0 ? 0 : underline + delta;
        else if (IS("br")) {
            if (!rich_append(rich, "\n", 1, STYLE(), link))
                return false;
        } else if (IS("a")) {
            link = -1;
            if (!closing) {
                char *href = tag_href(text + p, end - p);
                if (href && link_allowed(href)) {
                    char **links = reallocarray(rich->links, rich->link_count + 1, sizeof *links);
                    if (!links) {
                        free(href);
                        return false;
                    }
                    rich->links = links;
                    link = (int)rich->link_count;
                    rich->links[rich->link_count++] = href;
                } else {
                    free(href);
                }
            }
        }
#undef IS
        i = end + 1;
        plain = i;
    }
    FLUSH();
    return true;
#undef FLUSH
#undef STYLE
}

/* Drop leading and trailing white space (and empty runs at the ends). */
static void rich_trim(struct rich *rich)
{
    size_t start = 0, end = rich->length;
    while (start < end && isspace((unsigned char)rich->text[start]))
        ++start;
    while (end > start && isspace((unsigned char)rich->text[end - 1]))
        --end;
    if (start == 0 && end == rich->length)
        return;
    memmove(rich->text, rich->text + start, end - start);
    rich->length = end - start;
    if (rich->text)
        rich->text[rich->length] = '\0';
    size_t kept = 0;
    for (size_t r = 0; r < rich->run_count; ++r) {
        struct run run = rich->runs[r];
        size_t a = run.start > start ? run.start - start : 0;
        size_t b = run.end > start ? run.end - start : 0;
        if (b > rich->length)
            b = rich->length;
        if (a < b) {
            run.start = a, run.end = b;
            rich->runs[kept++] = run;
        }
    }
    rich->run_count = kept;
}

/* Icons */

static void icon_free(struct icon *icon)
{
    free(icon->pixels);
    *icon = (struct icon){0};
}

/* Scale premultiplied ARGB: averaging boxes when shrinking, bilinear when
   growing. */
static bool icon_scale(const struct icon *source, int width, int height, struct icon *out)
{
    *out = (struct icon){0};
    if (width < 1 || height < 1)
        return false;
    uint32_t *pixels = malloc((size_t)width * (size_t)height * 4);
    if (!pixels)
        return false;
    int sw = source->width, sh = source->height;
    bool shrink = width <= sw && height <= sh;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            uint32_t sum[4] = {0};
            if (shrink) {
                int x0 = (int)((int64_t)x * sw / width), x1 = (int)((int64_t)(x + 1) * sw / width);
                int y0 = (int)((int64_t)y * sh / height), y1 = (int)((int64_t)(y + 1) * sh / height);
                if (x1 <= x0)
                    x1 = x0 + 1;
                if (y1 <= y0)
                    y1 = y0 + 1;
                uint64_t total[4] = {0};
                for (int sy = y0; sy < y1; ++sy)
                    for (int sx = x0; sx < x1; ++sx) {
                        uint32_t p = source->pixels[(size_t)sy * (size_t)sw + (size_t)sx];
                        for (int c = 0; c < 4; ++c)
                            total[c] += p >> (c * 8) & 0xff;
                    }
                uint64_t area = (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
                for (int c = 0; c < 4; ++c)
                    sum[c] = (uint32_t)((total[c] + area / 2) / area);
            } else {
                double fx = (x + 0.5) * sw / width - 0.5, fy = (y + 0.5) * sh / height - 0.5;
                if (fx < 0)
                    fx = 0;
                if (fy < 0)
                    fy = 0;
                int ix = (int)fx, iy = (int)fy;
                int jx = ix + 1 < sw ? ix + 1 : ix, jy = iy + 1 < sh ? iy + 1 : iy;
                double ax = fx - ix, ay = fy - iy;
                uint32_t p00 = source->pixels[(size_t)iy * (size_t)sw + (size_t)ix];
                uint32_t p01 = source->pixels[(size_t)iy * (size_t)sw + (size_t)jx];
                uint32_t p10 = source->pixels[(size_t)jy * (size_t)sw + (size_t)ix];
                uint32_t p11 = source->pixels[(size_t)jy * (size_t)sw + (size_t)jx];
                for (int c = 0; c < 4; ++c) {
                    double top = (p00 >> (c * 8) & 0xff) * (1 - ax) + (p01 >> (c * 8) & 0xff) * ax;
                    double bottom = (p10 >> (c * 8) & 0xff) * (1 - ax) + (p11 >> (c * 8) & 0xff) * ax;
                    sum[c] = (uint32_t)lround(top * (1 - ay) + bottom * ay);
                }
            }
            pixels[(size_t)y * (size_t)width + (size_t)x] = sum[3] << 24 | sum[2] << 16 | sum[1] << 8 | sum[0];
        }
    }
    *out = (struct icon){pixels, width, height};
    return true;
}

/* Fit within box × box, keeping the shape. */
static void fit_box(int width, int height, int box, int *out_width, int *out_height)
{
    if (width >= height) {
        *out_width = box;
        *out_height = (int)lround((double)height * box / width);
    } else {
        *out_height = box;
        *out_width = (int)lround((double)width * box / height);
    }
    if (*out_width < 1)
        *out_width = 1;
    if (*out_height < 1)
        *out_height = 1;
}

/* Keep a decoded icon at most ICON_KEEP pixels on a side. */
static void icon_keep(struct icon *icon)
{
    if (icon->width <= ICON_KEEP && icon->height <= ICON_KEEP)
        return;
    int width, height;
    fit_box(icon->width, icon->height, ICON_KEEP, &width, &height);
    struct icon smaller;
    if (icon_scale(icon, width, height, &smaller)) {
        icon_free(icon);
        *icon = smaller;
    }
}

/* The image-data hint: width, height, rowstride, has alpha, bits per
   sample, channels and the bytes, checked against each other before any
   byte is read. */
static bool icon_from_data(struct icon *icon, int32_t width, int32_t height, int32_t stride, int alpha, int32_t bits,
                           int32_t channels, const uint8_t *data, size_t size)
{
    *icon = (struct icon){0};
    if (width < 1 || height < 1 || width > MAX_IMAGE_SIDE || height > MAX_IMAGE_SIDE || bits != 8 ||
        channels != (alpha ? 4 : 3) || stride < width * channels)
        return false;
    size_t needed = (size_t)stride * (size_t)(height - 1) + (size_t)width * (size_t)channels;
    if (size < needed)
        return false;
    uint32_t *pixels = malloc((size_t)width * (size_t)height * 4);
    if (!pixels)
        return false;
    for (int y = 0; y < height; ++y) {
        const uint8_t *row = data + (size_t)y * (size_t)stride;
        for (int x = 0; x < width; ++x) {
            const uint8_t *p = row + (size_t)x * (size_t)channels;
            uint32_t a = alpha ? p[3] : 255;
            uint32_t r = (p[0] * a + 127) / 255, g = (p[1] * a + 127) / 255, b = (p[2] * a + 127) / 255;
            pixels[(size_t)y * (size_t)width + (size_t)x] = a << 24 | r << 16 | g << 8 | b;
        }
    }
    *icon = (struct icon){pixels, width, height};
    icon_keep(icon);
    return true;
}

/* A file:// URI's path, percent-decoded, or an absolute path as it is. */
static char *icon_path(const char *text)
{
    if (strncmp(text, "file://", 7) == 0) {
        const char *p = text + 7;
        if (*p != '/') {
            p = strchr(p, '/'); /* file://host/path */
            if (!p)
                return NULL;
        }
        char *out = malloc(strlen(p) + 1);
        if (!out)
            return NULL;
        size_t o = 0;
        for (; *p; ++p) {
            if (p[0] == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
                char hex[3] = {p[1], p[2], 0};
                char c = (char)strtol(hex, NULL, 16);
                if (c == '\0') {
                    free(out);
                    return NULL;
                }
                out[o++] = c;
                p += 2;
            } else {
                out[o++] = *p;
            }
        }
        out[o] = '\0';
        return out;
    }
    return text[0] == '/' ? strdup(text) : NULL;
}

static bool icon_from_file(struct icon *icon, const char *path)
{
    *icon = (struct icon){0};
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    DeskImage image;
    char error[128];
    bool ok = desk_image_load(file, &image, 64u << 20, DESK_IMAGE_SHRINK, error, sizeof error);
    fclose(file);
    if (!ok)
        return false;
    if (!image.width || !image.height || image.width > INT_MAX / 4 / image.height) {
        free(image.pixels);
        return false;
    }
    size_t count = (size_t)image.width * image.height;
    uint32_t *pixels = malloc(count * 4);
    if (!pixels) {
        free(image.pixels);
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        const unsigned char *p = image.pixels + i * 4;
        pixels[i] = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    }
    free(image.pixels);
    *icon = (struct icon){pixels, (int)image.width, (int)image.height};
    icon_keep(icon);
    return true;
}

/* Named icons drawn as Nerd Font glyphs (Font Awesome's range), since there
   is no icon theme. A trailing '*' matches a prefix; "-symbolic" is ignored. */
static const struct {
    const char *name;
    uint32_t glyph;
} glyphs[] = {
    {"dialog-information", 0xf05a},
    {"dialog-warning", 0xf071},
    {"dialog-error", 0xf057},
    {"dialog-question", 0xf059},
    {"dialog-password", 0xf084},
    {"audio-volume-muted", 0xf026},
    {"audio-volume-low", 0xf027},
    {"audio-volume-medium", 0xf027},
    {"audio-volume-high", 0xf028},
    {"audio-volume*", 0xf028},
    {"audio-input-microphone-muted", 0xf131},
    {"microphone-sensitivity-muted", 0xf131},
    {"audio-input-microphone*", 0xf130},
    {"microphone*", 0xf130},
    {"display-brightness*", 0xf185},
    {"brightness*", 0xf185},
    {"bluetooth*", 0xf293},
    {"network-wired*", 0xf0e8},
    {"network*", 0xf1eb},
    {"battery-empty", 0xf244},
    {"battery-caution", 0xf243},
    {"battery-low", 0xf243},
    {"battery-medium", 0xf242},
    {"battery-good", 0xf241},
    {"battery*", 0xf240},
    {"mail*", 0xf0e0},
    {"web-browser", 0xf0ac},
    {"camera*", 0xf030},
    {"folder-download", 0xf019},
    {"download*", 0xf019},
    {"folder*", 0xf07b},
    {"user-trash*", 0xf1f8},
    {"appointment*", 0xf073},
    {"x-office-calendar", 0xf073},
    {"media-playback*", 0xf04b},
    {"audio-x-generic", 0xf001},
    {"input-keyboard", 0xf11c},
    {"computer", 0xf108},
    {"system-software-update", 0xf021},
    {"emblem-ok*", 0xf00c},
    {"object-select", 0xf00c},
    {"preferences-desktop-notification*", 0xf0f3},
    {"notification*", 0xf0f3},
    {"call-start", 0xf095},
    {"phone*", 0xf095},
    {"im-*", 0xf075},
    {"security*", 0xf023},
    {"system-lock-screen", 0xf023},
    {"system-shutdown", 0xf011},
    {"printer*", 0xf02f},
    {"media-optical*", 0xf0a0},
    {"drive*", 0xf0a0},
};

static uint32_t glyph_for(const char *name)
{
    char base[128];
    size_t length = strlen(name);
    if (length >= sizeof base)
        return 0;
    memcpy(base, name, length + 1);
    if (length > 9 && strcmp(base + length - 9, "-symbolic") == 0)
        base[length -= 9] = '\0';
    for (size_t i = 0; i < sizeof glyphs / sizeof *glyphs; ++i) {
        const char *entry = glyphs[i].name;
        size_t entry_length = strlen(entry);
        if (entry[entry_length - 1] == '*' ? strncmp(base, entry, entry_length - 1) == 0 : strcmp(base, entry) == 0)
            return glyphs[i].glyph;
    }
    return 0;
}

/* Notifications */

static void note_free(struct note *note)
{
    free(note->app);
    rich_free(&note->summary);
    rich_free(&note->body);
    for (size_t i = 0; i < note->button_count; ++i) {
        free(note->buttons[i].key);
        free(note->buttons[i].label);
    }
    icon_free(&note->image);
    icon_free(&note->scaled);
    free(note->hits);
    free(note);
}

static struct note *note_find(struct notify *n, uint32_t id)
{
    for (size_t i = 0; i < n->count; ++i)
        if (n->notes[i]->id == id)
            return n->notes[i];
    return NULL;
}

static struct note *history_find(struct notify *n, uint32_t id)
{
    for (size_t i = 0; i < n->history_count; ++i)
        if (n->history[i]->id == id)
            return n->history[i];
    return NULL;
}

static int32_t note_timeout(const struct notify *n, const struct note *note)
{
    if (note->timeout > 0)
        return note->timeout;
    if (note->timeout == 0 || note->urgency == URGENCY_CRITICAL)
        return 0;
    return note->urgency == URGENCY_LOW ? n->config.timeout * 3 / 5 : n->config.timeout;
}

/* Start (or restart) a shown notification's timer. */
static void note_start_timer(struct notify *n, struct note *note)
{
    int32_t timeout = note_timeout(n, note);
    note->timed = timeout > 0;
    note->remaining = timeout;
    note->deadline = now_ms() + timeout;
}

static void note_show(struct notify *n, struct note *note)
{
    note->shown = true;
    note->seq = ++n->next_seq;
    note_start_timer(n, note);
}

static size_t shown_count(const struct notify *n)
{
    size_t shown = 0;
    for (size_t i = 0; i < n->count; ++i)
        shown += n->notes[i]->shown;
    return shown;
}

/* Fill free places from the waiting ones: critical first, then oldest. */
static void promote(struct notify *n)
{
    size_t shown = shown_count(n);
    while (shown < (size_t)n->config.max_visible) {
        struct note *next = NULL;
        for (size_t i = 0; i < n->count; ++i) {
            struct note *note = n->notes[i];
            if (!note->shown && (!next || (note->urgency == URGENCY_CRITICAL && next->urgency != URGENCY_CRITICAL)))
                next = note;
        }
        if (!next)
            break;
        note_show(n, next);
        ++shown;
    }
}

static void emit_closed(struct notify *n, uint32_t id, uint32_t reason)
{
    sd_bus_emit_signal(n->bus, NOTIFY_PATH, NOTIFY_INTERFACE, "NotificationClosed", "uu", id, reason);
}

static void emit_property(struct notify *n, const char *property)
{
    sd_bus_emit_properties_changed(n->bus, DESK_NOTIFY_PATH, DESK_NOTIFY_INTERFACE, property, NULL);
}

/* History. With the persistence capability a notification lives on there
   until it's invoked, removed or cleared, so senders only hear it closed
   then, and its actions keep working from the panel. */

static void history_remove_at(struct notify *n, size_t index)
{
    memmove(&n->history[index], &n->history[index + 1], (n->history_count - index - 1) * sizeof *n->history);
    --n->history_count;
}

/* Drop the oldest beyond [history] size. */
static void history_trim(struct notify *n)
{
    while (n->history_count > (size_t)n->config.history_size) {
        struct note *oldest = n->history[0];
        history_remove_at(n, 0);
        if (!oldest->closed_sent)
            emit_closed(n, oldest->id, CLOSE_EXPIRED);
        note_free(oldest);
    }
}

/* Keep a notification that left the screen (or never reached it). Transient
   ones aren't kept. */
static void history_add(struct notify *n, struct note *note, bool unread)
{
    note->shown = false;
    note->hit_count = 0;
    struct note **history = NULL;
    if (!note->transient && n->config.history_size > 0)
        history = grow(n->history, &n->history_capacity, n->history_count + 1, sizeof *history);
    if (!history) {
        if (!note->closed_sent)
            emit_closed(n, note->id, CLOSE_EXPIRED);
        note_free(note);
        return;
    }
    n->history = history;
    note->unread = unread && !n->panel_open;
    n->history[n->history_count++] = note;
    history_trim(n);
    unread_sync(n);
    panel_redraw(n);
}

/* Remove one entry, telling its sender why unless it already knows. */
static void history_remove(struct notify *n, struct note *note, uint32_t reason)
{
    for (size_t i = 0; i < n->history_count; ++i) {
        if (n->history[i] != note)
            continue;
        history_remove_at(n, i);
        break;
    }
    if (n->hover_id == note->id)
        n->hover_id = 0;
    if (n->press_id == note->id)
        n->press_id = 0;
    if (!note->closed_sent)
        emit_closed(n, note->id, reason == CLOSE_INVOKED ? CLOSE_DISMISSED : reason);
    note_free(note);
    unread_sync(n);
    panel_redraw(n);
}

static void history_clear(struct notify *n)
{
    while (n->history_count) {
        struct note *note = n->history[--n->history_count];
        if (!note->closed_sent)
            emit_closed(n, note->id, CLOSE_DISMISSED);
        note_free(note);
    }
    n->hover_id = n->press_id = 0;
    n->panel_scroll = 0;
    unread_sync(n);
    panel_redraw(n);
}

static void unread_sync(struct notify *n)
{
    uint32_t unread = 0;
    for (size_t i = 0; i < n->history_count; ++i)
        unread += n->history[i]->unread;
    if (unread != n->unread) {
        n->unread = unread;
        emit_property(n, "Unread");
    }
}

/* A dismissed card's actions can't run any more: its sender was told it closed. */
static void note_drop_actions(struct note *note)
{
    for (size_t i = 0; i < note->button_count; ++i) {
        free(note->buttons[i].key);
        free(note->buttons[i].label);
    }
    note->button_count = 0;
    note->has_default = false;
}

/* Take a card (or a waiting one) off the screen. Expired and flooded-out ones
   go to history unread without a signal; dismissed ones are closed and kept
   as read; invoked and called-off ones are closed and gone. Then fill its
   place and redraw (unless more are about to go: pass update false). */
static void note_close(struct notify *n, struct note *note, uint32_t reason, bool update)
{
    for (size_t i = 0; i < n->count; ++i) {
        if (n->notes[i] != note)
            continue;
        memmove(&n->notes[i], &n->notes[i + 1], (n->count - i - 1) * sizeof *n->notes);
        --n->count;
        break;
    }
    if (n->hover_id == note->id)
        n->hover_id = 0;
    if (n->press_id == note->id)
        n->press_id = 0;
    switch (reason) {
    case CLOSE_EXPIRED:
    case CLOSE_UNDEFINED:
        history_add(n, note, true);
        break;
    case CLOSE_DISMISSED:
        emit_closed(n, note->id, CLOSE_DISMISSED);
        note->closed_sent = true;
        note_drop_actions(note);
        history_add(n, note, false);
        break;
    default:
        emit_closed(n, note->id, reason == CLOSE_INVOKED ? CLOSE_DISMISSED : reason);
        note_free(note);
        break;
    }
    if (update) {
        promote(n);
        stack_update(n);
        timer_arm(n);
    }
}

/* Timers: one timerfd for the nearest deadline. */

static void timer_arm(struct notify *n)
{
    int64_t next = 0;
    if (!n->paused) {
        for (size_t i = 0; i < n->count; ++i) {
            const struct note *note = n->notes[i];
            if (note->shown && note->timed && (!next || note->deadline < next))
                next = note->deadline;
        }
    }
    if (n->osd.active && (!next || n->osd.deadline < next))
        next = n->osd.deadline;
    struct itimerspec spec = {0};
    if (next) {
        if (next < 1)
            next = 1;
        spec.it_value.tv_sec = next / 1000;
        spec.it_value.tv_nsec = (long)(next % 1000) * 1000000;
    }
    timerfd_settime(n->timer_fd, TFD_TIMER_ABSTIME, &spec, NULL);
}

static void timer_fired(struct notify *n)
{
    uint64_t expirations;
    if (read(n->timer_fd, &expirations, sizeof expirations) < 0 && errno != EAGAIN)
        return;
    int64_t now = now_ms();
    if (n->osd.active && n->osd.deadline <= now) {
        n->osd.active = false;
        emit_closed(n, n->osd.id, CLOSE_EXPIRED);
        osd_update(n);
    }
    if (n->paused) {
        timer_arm(n);
        return;
    }
    bool closed = false;
    for (size_t i = 0; i < n->count;) {
        struct note *note = n->notes[i];
        if (note->shown && note->timed && note->deadline <= now) {
            note_close(n, note, CLOSE_EXPIRED, false);
            closed = true;
        } else {
            ++i;
        }
    }
    if (closed) {
        promote(n);
        stack_update(n);
    }
    timer_arm(n);
}

/* The pointer over the stack holds every timer. */
static void pause_timers(struct notify *n, bool pause)
{
    if (pause == n->paused)
        return;
    int64_t now = now_ms();
    for (size_t i = 0; i < n->count; ++i) {
        struct note *note = n->notes[i];
        if (!note->shown || !note->timed)
            continue;
        if (pause)
            note->remaining = note->deadline > now ? note->deadline - now : 0;
        else
            note->deadline = now + note->remaining + HOVER_GRACE;
    }
    n->paused = pause;
    timer_arm(n);
}

/* Fonts and colors */

static uint32_t color(const struct notify *n, enum desk_role role)
{
    return 0xff000000u | n->palette.rgb[role];
}

static void palette_defaults(DeskPalette *palette)
{
    static const uint32_t defaults[DESK_ROLE_COUNT] = {
        [DESK_BACKGROUND] = 0x1d2021,       [DESK_FOREGROUND] = 0xebdbb2,
        [DESK_ACCENT] = 0x83a598,           [DESK_HIGHLIGHT] = 0xfabd2f,
        [DESK_MUTED] = 0x928374,            [DESK_SELECTION_BACKGROUND] = 0x504945,
        [DESK_SELECTION_FOREGROUND] = 0xfbf1c7, [DESK_BORDER_ACTIVE] = 0x83a598,
        [DESK_BORDER_INACTIVE] = 0x3c3836,  [DESK_URGENT] = 0xfb4934,
    };
    memcpy(palette->rgb, defaults, sizeof defaults);
}

static void palette_reload(struct notify *n)
{
    DeskPalette palette;
    if (n->palette_path && desk_palette_load(n->palette_path, &palette) == 0)
        n->palette = palette;
}

static void fonts_close(struct notify *n)
{
    for (int i = 0; i < FONT_COUNT; ++i) {
        bool shared = false;
        for (int j = 0; j < i; ++j)
            shared |= n->fonts[j] == n->fonts[i];
        if (!shared && n->fonts[i])
            desk_font_close(n->fonts[i]);
    }
    memset(n->fonts, 0, sizeof n->fonts);
}

/* Open the fonts at scale, or resize them. Return false when the regular
   font can't be opened; the styled ones fall back to it. */
static bool fonts_at(struct notify *n, double scale)
{
    static const char *const styles[FONT_COUNT] = {"", ":bold", ":italic", ":bold:italic", "", ""};
    int size = n->config.font_size;
    int small = (int)lround(size * 11.0 / 13.0), icon = (int)lround(size * 30.0 / 13.0);
    const int sizes[FONT_COUNT] = {size, size, size, size, small > 6 ? small : 6, icon};
    if (n->fonts[0] && scale == n->font_scale)
        return true;
    if (n->fonts[0]) {
        for (int i = 0; i < FONT_COUNT; ++i) {
            bool shared = false;
            for (int j = 0; j < i; ++j)
                shared |= n->fonts[j] == n->fonts[i];
            if (!shared)
                desk_font_resize(n->fonts[i], sizes[i] * scale);
        }
        n->font_scale = scale;
        return true;
    }
    char error[256];
    for (int i = 0; i < FONT_COUNT; ++i) {
        char pattern[sizeof n->config.family + 16];
        snprintf(pattern, sizeof pattern, "%s%s", n->config.family, styles[i]);
        n->fonts[i] = desk_font_open(pattern, sizes[i] * scale, error, sizeof error);
        if (!n->fonts[i]) {
            if (i == 0) {
                fprintf(stderr, "notify: %s\n", error);
                return false;
            }
            n->fonts[i] = n->fonts[0];
        }
    }
    n->font_scale = scale;
    return true;
}

static DeskFont *style_font(struct notify *n, unsigned style)
{
    return n->fonts[style & (STYLE_BOLD | STYLE_ITALIC)];
}

/* Layout */

static int px(double logical, double scale)
{
    return (int)lround(logical * scale);
}

/* The style of the byte at offset, advancing *run along the runs. */
static const struct run *run_at(const struct rich *rich, size_t offset, size_t *run)
{
    while (*run + 1 < rich->run_count && rich->runs[*run].end <= offset)
        ++*run;
    return rich->run_count ? &rich->runs[*run] : NULL;
}

/* Break one line starting at start within limit pixels: at the last space
   that fits, else at the last character that fits (at least one). *next is
   where the following line starts. */
static struct line break_line(struct notify *n, const struct rich *rich, unsigned base, size_t start, int limit,
                              size_t *next)
{
    size_t run = 0, space = SIZE_MAX;
    int x = 0;
    const char *end = rich->text + rich->length;
    for (size_t i = start; i < rich->length;) {
        const char *p = rich->text + i;
        uint32_t code = desk_utf8_next(&p, end);
        size_t after = (size_t)(p - rich->text);
        if (code == '\n') {
            *next = after;
            return (struct line){start, i, false};
        }
        const struct run *r = run_at(rich, i, &run);
        int width = desk_char_width(style_font(n, base | (r ? r->style : 0)), code);
        if (x + width > limit && i > start) {
            if (space != SIZE_MAX && space > start) {
                size_t resume = space + 1;
                while (resume < rich->length && rich->text[resume] == ' ')
                    ++resume;
                *next = resume;
                return (struct line){start, space, false};
            }
            *next = i;
            return (struct line){start, i, false};
        }
        x += width;
        if (code == ' ')
            space = i;
        i = after;
    }
    *next = rich->length;
    return (struct line){start, rich->length, false};
}

/* Wrap into at most max lines; when text is left over, the last line is
   rebroken with room for an ellipsis. */
static int wrap(struct notify *n, const struct rich *rich, unsigned base, int width, int max, struct line *lines)
{
    static const char ellipsis[] = "…";
    int count = 0;
    size_t pos = 0;
    while (pos < rich->length && count < max) {
        size_t next;
        struct line line = break_line(n, rich, base, pos, width, &next);
        if (count == max - 1 && next < rich->length) {
            int room = width - desk_text_width(style_font(n, base), ellipsis, sizeof ellipsis - 1);
            line = break_line(n, rich, base, pos, room > 0 ? room : 1, &next);
            line.ellipsis = true;
        }
        lines[count++] = line;
        pos = next;
    }
    return count;
}

static bool note_has_icon(const struct note *note)
{
    return note->image.pixels || note->glyph || note->letter;
}

/* Lay a card out at scale: line breaks, the scaled icon and its height. */
static void note_layout(struct notify *n, struct note *note, double scale)
{
    int width = px(n->config.width, scale), pad = px(CARD_PADDING, scale), icon = px(ICON_SIZE, scale);
    int text_x = pad + (note_has_icon(note) ? icon + pad : 0);
    int text_width = width - text_x - pad;
    if (text_width < 1)
        text_width = 1;
    note->summary_line_count = wrap(n, &note->summary, STYLE_BOLD, text_width, SUMMARY_LINES, note->summary_lines);
    note->body_line_count = wrap(n, &note->body, 0, text_width, n->config.body_lines, note->body_lines);

    int line = desk_font_metrics(n->fonts[0]).height;
    /* The first line has the app name and the time. */
    int y = pad + desk_font_metrics(n->fonts[FONT_SMALL]).height + px(2, scale);
    y += note->summary_line_count * line;
    if (note->body_line_count)
        y += px(4, scale) + note->body_line_count * line;
    if (note_has_icon(note) && y < pad + icon)
        y = pad + icon;
    if (note->button_count)
        y += px(10, scale) + line + px(10, scale);
    note->height = y + pad;

    if (note->image.pixels) {
        int w, h;
        fit_box(note->image.width, note->image.height, icon, &w, &h);
        if (note->scaled.width != w || note->scaled.height != h) {
            icon_free(&note->scaled);
            icon_scale(&note->image, w, h, &note->scaled);
        }
    }
}

static bool corner_bottom(const struct notify *n)
{
    return n->config.corner == CORNER_BOTTOM_LEFT || n->config.corner == CORNER_BOTTOM_RIGHT;
}

static bool corner_right(const struct notify *n)
{
    return n->config.corner == CORNER_TOP_RIGHT || n->config.corner == CORNER_BOTTOM_RIGHT;
}

/* The shown notifications from the top of the surface down: newest nearest
   the corner. Return how many. */
static size_t stack_order(const struct notify *n, struct note **out)
{
    size_t count = 0;
    for (size_t i = 0; i < n->count; ++i)
        if (n->notes[i]->shown && count < MAX_VISIBLE_LIMIT)
            out[count++] = n->notes[i];
    bool bottom = corner_bottom(n);
    for (size_t i = 1; i < count; ++i)
        for (size_t j = i; j > 0 && (bottom ? out[j]->seq < out[j - 1]->seq : out[j]->seq > out[j - 1]->seq); --j) {
            struct note *swap = out[j];
            out[j] = out[j - 1];
            out[j - 1] = swap;
        }
    return count;
}

/* Lay out every shown card at scale and return the stack's logical height. */
static int stack_layout(struct notify *n, double scale)
{
    struct note *order[MAX_VISIBLE_LIMIT];
    size_t count = stack_order(n, order);
    int y = 0, gap = px(n->config.gap, scale);
    for (size_t i = 0; i < count; ++i) {
        note_layout(n, order[i], scale);
        order[i]->y = y;
        y += order[i]->height + gap;
    }
    if (count)
        y -= gap;
    return (int)ceil(y / scale);
}

/* Drawing */

static bool add_hit(struct note *note, struct hit hit)
{
    struct hit *hits = grow(note->hits, &note->hit_capacity, note->hit_count + 1, sizeof *hits);
    if (!hits)
        return false;
    note->hits = hits;
    note->hits[note->hit_count++] = hit;
    return true;
}

static void draw_lines(struct notify *n, DeskCanvas *canvas, struct note *note, const struct rich *rich,
                       const struct line *lines, int count, unsigned base, int left, int x, int top, uint32_t argb,
                       double scale)
{
    DeskFontMetrics metrics = desk_font_metrics(n->fonts[0]);
    int thickness = px(1, scale) > 0 ? px(1, scale) : 1;
    for (int l = 0; l < count; ++l) {
        int baseline = top + l * metrics.height + metrics.ascent;
        int cx = x;
        size_t run = 0;
        for (size_t at = lines[l].start; at < lines[l].end;) {
            const struct run *r = run_at(rich, at, &run);
            size_t stop = r && r->end < lines[l].end ? r->end : lines[l].end;
            unsigned style = base | (r ? r->style : 0);
            bool link = r && r->link >= 0;
            uint32_t ink = link ? color(n, DESK_ACCENT) : argb;
            int start = cx;
            cx = desk_text_draw(style_font(n, style), canvas, cx, baseline, rich->text + at, stop - at, ink);
            if (style & STYLE_UNDERLINE || link)
                desk_canvas_fill(canvas, start, baseline + thickness, cx - start, thickness, ink);
            if (link)
                add_hit(note, (struct hit){start - left, top + l * metrics.height - note->y,
                                           cx - start, metrics.height, HIT_LINK, r->link});
            at = stop;
        }
        if (lines[l].ellipsis)
            desk_text_draw(style_font(n, base), canvas, cx, baseline, "…", 3, argb);
    }
}

static void draw_icon(struct notify *n, DeskCanvas *canvas, const struct note *note, int left, int top, int size)
{
    if (note->scaled.pixels) {
        desk_canvas_blit(canvas, left + (size - note->scaled.width) / 2, top + (size - note->scaled.height) / 2,
                         note->scaled.pixels, note->scaled.width, note->scaled.height);
        return;
    }
    uint32_t code = note->glyph ? note->glyph : note->letter;
    uint32_t ink = color(n, DESK_ACCENT);
    if (!note->glyph) {
        desk_canvas_fill(canvas, left, top, size, size, color(n, DESK_SELECTION_BACKGROUND));
        ink = color(n, DESK_SELECTION_FOREGROUND);
    }
    DeskFont *font = n->fonts[FONT_ICON];
    int above, below;
    desk_char_ink(font, code, &above, &below);
    char text[4];
    size_t length = 0;
    put_utf8(text, &length, code);
    int x = left + (size - desk_char_width(font, code)) / 2;
    int baseline = top + (size - (above + below)) / 2 + above;
    desk_text_draw(font, canvas, x, baseline, text, length, ink);
}

/* Draw a card with its left edge at left; its hits are kept relative to
   its corner. */
static void draw_card(struct notify *n, DeskCanvas *canvas, struct note *note, int left, double scale)
{
    int width = px(n->config.width, scale), top = note->y, height = note->height;
    int right = left + width;
    int pad = px(CARD_PADDING, scale), icon = px(ICON_SIZE, scale);
    int border = px(CARD_BORDER, scale) > 0 ? px(CARD_BORDER, scale) : 1;
    note->hit_count = 0;

    enum desk_role edge = note->urgency == URGENCY_CRITICAL ? DESK_URGENT
                        : note->urgency == URGENCY_LOW || note->closed_sent ? DESK_BORDER_INACTIVE
                                                                             : DESK_BORDER_ACTIVE;
    desk_canvas_clip(canvas, left, top, right, top + height);
    desk_canvas_fill(canvas, left, top, width, height, color(n, edge));
    desk_canvas_fill(canvas, left + border, top + border, width - 2 * border, height - 2 * border,
                     color(n, DESK_BACKGROUND));

    int text_x = left + pad;
    if (note_has_icon(note)) {
        draw_icon(n, canvas, note, left + pad, top + pad, icon);
        text_x += icon + pad;
    }
    desk_canvas_clip(canvas, left, top, right - pad, top + height);
    int y = top + pad;

    /* The app name, and the time on the right. */
    DeskFont *small_font = n->fonts[FONT_SMALL];
    DeskFontMetrics small = desk_font_metrics(small_font);
    char when[16] = "";
    struct tm tm;
    if (localtime_r(&note->received, &tm))
        strftime(when, sizeof when, "%H:%M", &tm);
    int when_width = desk_text_width(small_font, when, strlen(when));
    desk_text_draw(small_font, canvas, right - pad - when_width, y + small.ascent, when, strlen(when),
                   color(n, DESK_MUTED));
    int room = right - pad - when_width - px(8, scale) - text_x;
    size_t fit = desk_text_fit(small_font, note->app, strlen(note->app), room > 0 ? room : 0);
    desk_text_draw(small_font, canvas, text_x, y + small.ascent, note->app, fit, color(n, DESK_MUTED));
    y += small.height + px(2, scale);

    int line = desk_font_metrics(n->fonts[0]).height;
    uint32_t summary_ink = note->urgency == URGENCY_CRITICAL ? color(n, DESK_URGENT) : color(n, DESK_FOREGROUND);
    draw_lines(n, canvas, note, &note->summary, note->summary_lines, note->summary_line_count, STYLE_BOLD, left,
               text_x, y, summary_ink, scale);
    y += note->summary_line_count * line;
    if (note->body_line_count) {
        y += px(4, scale);
        draw_lines(n, canvas, note, &note->body, note->body_lines, note->body_line_count, 0, left, text_x, y,
                   color(n, DESK_FOREGROUND), scale);
    }

    if (note->button_count) {
        int button_height = line + px(10, scale), spacing = px(6, scale);
        int bottom = top + height - pad, button_top = bottom - button_height;
        int total = width - 2 * pad - spacing * (int)(note->button_count - 1);
        for (size_t i = 0; i < note->button_count; ++i) {
            int bx = left + pad + (int)i * (total / (int)note->button_count + spacing);
            int w = total / (int)note->button_count;
            bool hover = n->hover_id == note->id && n->hover_kind == HIT_ACTION && n->hover_index == (int)i;
            uint32_t fill = hover ? color(n, DESK_SELECTION_BACKGROUND)
                                  : (0x1f000000u | n->palette.rgb[DESK_FOREGROUND]);
            uint32_t ink = hover ? color(n, DESK_SELECTION_FOREGROUND) : color(n, DESK_FOREGROUND);
            desk_canvas_clip(canvas, left, top, right, top + height);
            desk_canvas_fill(canvas, bx, button_top, w, button_height, fill);
            const char *label = note->buttons[i].label;
            size_t length = strlen(label);
            int inner = w - px(12, scale);
            size_t label_fit = desk_text_fit(n->fonts[0], label, length, inner > 0 ? inner : 1);
            int text_width = desk_text_width(n->fonts[0], label, label_fit);
            DeskFontMetrics metrics = desk_font_metrics(n->fonts[0]);
            desk_canvas_clip(canvas, bx, button_top, bx + w, button_top + button_height);
            desk_text_draw(n->fonts[0], canvas, bx + (w - text_width) / 2,
                           button_top + (button_height - metrics.height) / 2 + metrics.ascent, label, label_fit,
                           ink);
            add_hit(note, (struct hit){bx - left, button_top - top, w, button_height, HIT_ACTION, (int)i});
        }
    }
    desk_canvas_clip(canvas, 0, 0, canvas->width, canvas->height);
}

/* The surface under the pointer, if it's one of the two that take clicks. */
static DeskWindow *pointer_window(struct notify *n)
{
    if (n->pointer_in && n->stack_open)
        return &n->stack;
    if (n->pointer_panel && n->panel_open)
        return &n->panel;
    return NULL;
}

/* What's under the pointer: a card (on the stack or the panel) and a link
   or a button in it, or one of the panel's header buttons (kind HIT_PANEL,
   no card). */
static struct note *hit_test(struct notify *n, int *kind, int *index)
{
    *kind = -1;
    *index = -1;
    DeskWindow *window = pointer_window(n);
    if (!window)
        return NULL;
    double scale = desk_window_scale(window);
    int x = (int)(n->pointer_x * scale), y = (int)(n->pointer_y * scale);
    bool panel = window == &n->panel;
    int left = 0;
    if (panel) {
        for (int b = 0; b < PANEL_BUTTONS; ++b) {
            const struct hit *hit = &n->panel_hits[b];
            if (x >= hit->x && x < hit->x + hit->width && y >= hit->y && y < hit->y + hit->height) {
                *kind = HIT_PANEL;
                *index = b;
                return NULL;
            }
        }
        if (y < n->panel_list_top)
            return NULL;
        left = px(PANEL_PADDING, scale);
        if (x < left || x >= left + px(n->config.width, scale))
            return NULL;
    }
    struct note **list = panel ? n->history : n->notes;
    size_t count = panel ? n->history_count : n->count;
    for (size_t i = 0; i < count; ++i) {
        struct note *note = list[i];
        if ((!panel && !note->shown) || y < note->y || y >= note->y + note->height)
            continue;
        int cx = x - left, cy = y - note->y;
        for (size_t h = 0; h < note->hit_count; ++h) {
            const struct hit *hit = &note->hits[h];
            if (cx >= hit->x && cx < hit->x + hit->width && cy >= hit->y && cy < hit->y + hit->height) {
                *kind = hit->kind;
                *index = hit->index;
                break;
            }
        }
        return note;
    }
    return NULL;
}

static void cursor_update(struct notify *n)
{
    int kind, index;
    hit_test(n, &kind, &index);
    uint32_t shape = kind >= 0 ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    if (n->cursor && shape != n->cursor_shape) {
        wp_cursor_shape_device_v1_set_shape(n->cursor, n->pointer_serial, shape);
        n->cursor_shape = shape;
    }
}

static void stack_draw(void *data, DeskWindow *window)
{
    struct notify *n = data;
    double scale = desk_window_scale(window);
    if (!fonts_at(n, scale)) {
        n->quit = true;
        n->exit_status = EXIT_FAILED;
        return;
    }
    int height = stack_layout(n, scale);
    if (height > 0)
        desk_layer_set_size(window, n->config.width, height);

    DeskBuffer *buffer = desk_window_buffer(window, WL_SHM_FORMAT_ARGB8888);
    if (!buffer)
        return;
    memset(buffer->pixels, 0, buffer->size);
    DeskCanvas canvas = desk_canvas(buffer->pixels, buffer->width, buffer->height);
    struct note *order[MAX_VISIBLE_LIMIT];
    size_t count = stack_order(n, order);
    struct wl_region *region = wl_compositor_create_region(n->globals.compositor);
    for (size_t i = 0; i < count; ++i) {
        draw_card(n, &canvas, order[i], 0, scale);
        int top = (int)floor(order[i]->y / scale), bottom = (int)ceil((order[i]->y + order[i]->height) / scale);
        wl_region_add(region, 0, top, n->config.width, bottom - top);
    }
    wl_surface_set_input_region(window->surface, region);
    wl_region_destroy(region);
    desk_window_commit(window, buffer);
    cursor_update(n);
}

static void stack_close_event(void *data, DeskWindow *window)
{
    (void)window;
    struct notify *n = data;
    n->stack_closed = true;
}

static const DeskWindowListener stack_listener = {
    .draw = stack_draw,
    .close = stack_close_event,
};

static void stack_close(struct notify *n)
{
    if (!n->stack_open)
        return;
    if (n->stack.fraction)
        n->last_fraction = n->stack.fraction;
    n->last_buffer_scale = n->stack.buffer_scale;
    desk_window_close(&n->stack);
    n->stack_open = false;
    if (n->pointer_in) {
        n->pointer_in = false;
        pause_timers(n, false);
    }
    n->hover_id = n->press_id = 0;
}

/* Open, resize, redraw or close the stack to match what's shown. */
static void stack_update(struct notify *n)
{
    if (!shown_count(n)) {
        stack_close(n);
        return;
    }
    if (n->stack_open) {
        desk_window_redraw(&n->stack);
        return;
    }
    /* Start at the last surface's scale, so the first frame is already sharp. */
    double scale = n->globals.viewporter && n->last_fraction ? n->last_fraction / 120.0 : n->last_buffer_scale;
    if (!fonts_at(n, scale)) {
        n->quit = true;
        n->exit_status = EXIT_FAILED;
        return;
    }
    bool bottom = corner_bottom(n), right = corner_right(n);
    int margin = n->config.margin;
    DeskLayerConfig config = {
        .layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        .anchor = (bottom ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) |
                  (right ? ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT : ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT),
        .width = n->config.width,
        .height = stack_layout(n, scale),
        .margin_top = bottom ? 0 : margin,
        .margin_bottom = bottom ? margin : 0,
        .margin_right = right ? margin : 0,
        .margin_left = right ? 0 : margin,
        .exclusive_zone = 0,
        .keyboard = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE,
    };
    if (!desk_layer_open(&n->stack, &n->globals, n->layer_shell, NULL, "notify", &config, &stack_listener, n)) {
        fprintf(stderr, "notify: can't create the popup surface\n");
        return;
    }
    n->stack.fraction = n->last_fraction;
    n->stack.buffer_scale = n->last_buffer_scale;
    n->stack_open = true;
}

/* The OSD */

static uint32_t next_id(struct notify *n)
{
    uint32_t id;
    do
        id = ++n->next_id;
    while (!id || note_find(n, id) || history_find(n, id) || (n->osd.active && n->osd.id == id));
    return id;
}

static void osd_draw(void *data, DeskWindow *window)
{
    struct notify *n = data;
    double scale = desk_window_scale(window);
    if (!fonts_at(n, scale)) {
        n->quit = true;
        n->exit_status = EXIT_FAILED;
        return;
    }
    DeskBuffer *buffer = desk_window_buffer(window, WL_SHM_FORMAT_ARGB8888);
    if (!buffer)
        return;
    DeskCanvas canvas = desk_canvas(buffer->pixels, buffer->width, buffer->height);
    int width = buffer->width, height = buffer->height;
    int border = px(CARD_BORDER, scale) > 0 ? px(CARD_BORDER, scale) : 1;
    int pad = px(OSD_PADDING, scale);
    const struct osd *osd = &n->osd;
    uint32_t ink = osd->muted ? color(n, DESK_MUTED) : color(n, DESK_ACCENT);
    uint32_t text_ink = osd->muted ? color(n, DESK_MUTED) : color(n, DESK_FOREGROUND);

    desk_canvas_fill(&canvas, 0, 0, width, height, color(n, osd->muted ? DESK_BORDER_INACTIVE : DESK_BORDER_ACTIVE));
    desk_canvas_fill(&canvas, border, border, width - 2 * border, height - 2 * border, color(n, DESK_BACKGROUND));

    int x = pad;
    if (osd->glyph) {
        DeskFont *font = n->fonts[FONT_ICON];
        int box = px(OSD_ICON, scale), above, below;
        desk_char_ink(font, osd->glyph, &above, &below);
        char text[4];
        size_t length = 0;
        put_utf8(text, &length, osd->glyph);
        int gx = x + (box - desk_char_width(font, osd->glyph)) / 2;
        int baseline = (height - (above + below)) / 2 + above;
        desk_text_draw(font, &canvas, gx, baseline, text, length, ink);
        x += box + px(12, scale);
    }

    char percent[8];
    snprintf(percent, sizeof percent, "%d%%", osd->value);
    DeskFont *font = n->fonts[0];
    DeskFontMetrics metrics = desk_font_metrics(font);
    int reserve = desk_text_width(font, "100%", 4);
    int text_width = desk_text_width(font, percent, strlen(percent));
    desk_text_draw(font, &canvas, width - pad - text_width, (height - metrics.height) / 2 + metrics.ascent, percent,
                   strlen(percent), text_ink);

    int bar_right = width - pad - reserve - px(12, scale);
    int bar_height = px(OSD_BAR, scale) > 0 ? px(OSD_BAR, scale) : 1;
    int bar_top = (height - bar_height) / 2;
    if (bar_right > x) {
        int full = bar_right - x;
        int level = osd->value > 100 ? 100 : osd->value < 0 ? 0 : osd->value;
        desk_canvas_fill(&canvas, x, bar_top, full, bar_height, 0x33000000u | n->palette.rgb[DESK_FOREGROUND]);
        desk_canvas_fill(&canvas, x, bar_top, (int)lround((double)full * level / 100), bar_height, ink);
    }

    /* It never takes the pointer. */
    struct wl_region *region = wl_compositor_create_region(n->globals.compositor);
    wl_surface_set_input_region(window->surface, region);
    wl_region_destroy(region);
    desk_window_commit(window, buffer);
}

static void osd_close_event(void *data, DeskWindow *window)
{
    (void)window;
    struct notify *n = data;
    n->osd_closed = true;
}

static const DeskWindowListener osd_listener = {
    .draw = osd_draw,
    .close = osd_close_event,
};

static void osd_window_close(struct notify *n)
{
    if (!n->osd_open)
        return;
    if (n->osd_window.fraction)
        n->last_fraction = n->osd_window.fraction;
    n->last_buffer_scale = n->osd_window.buffer_scale;
    desk_window_close(&n->osd_window);
    n->osd_open = false;
}

/* Whether caliv runs on this display with its OSD loaded (`caliv msg osd`
   answers): then it shows the levels itself, and ours would be a second. */
static bool caliv_shows_osd(void)
{
    const char *runtime = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
    if (!runtime || runtime[0] != '/')
        return false;
    if (!display || !*display)
        display = "wayland-0";
    const char *base = strrchr(display, '/');
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    int length = snprintf(address.sun_path, sizeof address.sun_path, "%s/caliv-%s.sock", runtime,
                          base ? base + 1 : display);
    if (length < 0 || (size_t)length >= sizeof address.sun_path)
        return false;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;
    bool shows = false;
    char reply = 0;
    struct pollfd poller = {fd, POLLIN, 0};
    if (connect(fd, (struct sockaddr *)&address, sizeof address) == 0 && write(fd, "osd", 4) == 4 &&
        shutdown(fd, SHUT_WR) == 0 && poll(&poller, 1, 150) == 1 && read(fd, &reply, 1) == 1)
        shows = reply == '0';
    close(fd);
    return shows;
}

/* Open, redraw or close the OSD's surface to match the slot. */
static void osd_update(struct notify *n)
{
    if (!n->osd.active) {
        osd_window_close(n);
        return;
    }
    if (n->osd_open) {
        desk_window_redraw(&n->osd_window);
        return;
    }
    if (caliv_shows_osd())
        return; /* The slot stays, for the D-Bus side; only the popup is caliv's. */
    int position = n->config.osd_position;
    DeskLayerConfig config = {
        .layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        .anchor = position == OSD_AT_TOP      ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
                : position == OSD_AT_BOTTOM   ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
                                              : 0,
        .width = n->config.osd_width,
        .height = OSD_HEIGHT,
        .margin_top = position == OSD_AT_TOP ? OSD_MARGIN : 0,
        .margin_bottom = position == OSD_AT_BOTTOM ? OSD_MARGIN : 0,
        .exclusive_zone = 0,
        .keyboard = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE,
    };
    if (!desk_layer_open(&n->osd_window, &n->globals, n->layer_shell, NULL, "notify-osd", &config, &osd_listener,
                         n)) {
        fprintf(stderr, "notify: can't create the OSD surface\n");
        return;
    }
    n->osd_window.fraction = n->last_fraction;
    n->osd_window.buffer_scale = n->last_buffer_scale;
    n->osd_open = true;
}

/* A notification with a value hint: the level popup. The same tag (or
   replacing its ID) updates it in place and restarts its timer; another
   tag takes the slot over. Return its ID. */
static uint32_t osd_notify(struct notify *n, const char *icon, uint32_t replaces, const char *sync, int64_t value,
                           bool muted, int32_t timeout)
{
    struct osd *osd = &n->osd;
    const char *tag = sync ? sync : "";
    bool same = osd->active && ((replaces && replaces == osd->id) || (tag[0] && strcmp(tag, osd->tag) == 0));
    if (osd->active && !same)
        emit_closed(n, osd->id, CLOSE_UNDEFINED);
    if (!same)
        osd->id = next_id(n);
    osd->active = true;
    snprintf(osd->tag, sizeof osd->tag, "%s", tag);
    osd->value = value < 0 ? 0 : value > MAX_OSD_VALUE ? MAX_OSD_VALUE : (int)value;
    osd->glyph = icon[0] && !strchr(icon, '/') ? glyph_for(icon) : 0;
    osd->muted = muted || (icon[0] && strstr(icon, "muted"));
    osd->deadline = now_ms() + (timeout > 0 ? timeout : n->config.osd_timeout);
    osd_update(n);
    timer_arm(n);
    return osd->id;
}

/* Do not disturb, kept across restarts in $XDG_STATE_HOME/notify/state */

static char *state_path(void)
{
    const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    char path[PATH_MAX];
    int length;
    if (state && state[0] == '/')
        length = snprintf(path, sizeof path, "%s/notify/state", state);
    else if (home && home[0])
        length = snprintf(path, sizeof path, "%s/.local/state/notify/state", home);
    else
        return NULL;
    return length > 0 && (size_t)length < sizeof path ? strdup(path) : NULL;
}

static void state_entry(void *data, const char *section, const char *key, const char *value, int line)
{
    (void)section;
    (void)line;
    struct notify *n = data;
    bool on;
    if (key && strcmp(key, "dnd") == 0 && desk_parse_bool(value, &on))
        n->dnd = on;
}

static void state_save(struct notify *n)
{
    if (!n->state_path)
        return;
    char *slash = strrchr(n->state_path, '/');
    *slash = '\0';
    int error = desk_mkdirs(n->state_path, 0700);
    *slash = '/';
    DeskAtomic atomic;
    if (!error)
        error = desk_atomic_open(&atomic, n->state_path, 0600);
    if (!error) {
        fprintf(atomic.file, "[state]\ndnd = %s\n", n->dnd ? "true" : "false");
        error = desk_atomic_commit(&atomic, true);
        desk_atomic_abort(&atomic);
    }
    if (error)
        fprintf(stderr, "notify: can't save %s: %s\n", n->state_path, strerror(error));
}

static void set_dnd(struct notify *n, bool on)
{
    if (on == n->dnd)
        return;
    n->dnd = on;
    state_save(n);
    emit_property(n, "Dnd");
    panel_redraw(n);
}

/* The history panel: a column down the stack's side of the screen with the
   history newest first, scrolled by the wheel, under a header with Do not
   disturb, Clear and close. */

static void panel_redraw(struct notify *n)
{
    if (n->panel_open)
        desk_window_redraw(&n->panel);
}

static const char *const panel_labels[PANEL_BUTTONS] = {"×", "Clear", "Do not disturb"};

static void panel_draw(void *data, DeskWindow *window)
{
    struct notify *n = data;
    double scale = desk_window_scale(window);
    if (!fonts_at(n, scale)) {
        n->quit = true;
        n->exit_status = EXIT_FAILED;
        return;
    }
    DeskBuffer *buffer = desk_window_buffer(window, WL_SHM_FORMAT_ARGB8888);
    if (!buffer)
        return;
    DeskCanvas canvas = desk_canvas(buffer->pixels, buffer->width, buffer->height);
    int width = buffer->width, height = buffer->height;
    int pad = px(PANEL_PADDING, scale), gap = px(n->config.gap, scale);
    int border = px(CARD_BORDER, scale) > 0 ? px(CARD_BORDER, scale) : 1;
    DeskFontMetrics metrics = desk_font_metrics(n->fonts[0]);
    int button_height = metrics.height + px(10, scale);
    int header = pad + button_height + pad;
    n->panel_list_top = header;

    desk_canvas_fill(&canvas, 0, 0, width, height, color(n, DESK_BACKGROUND));

    /* The list, newest first, laid out once to clamp the scroll. */
    int content = pad;
    for (size_t i = n->history_count; i-- > 0;) {
        note_layout(n, n->history[i], scale);
        content += n->history[i]->height + gap;
    }
    int visible = height - header;
    double most = (content - visible) / scale;
    if (n->panel_scroll > most)
        n->panel_scroll = most;
    if (n->panel_scroll < 0)
        n->panel_scroll = 0;
    int y = header + pad - px(n->panel_scroll, scale);
    for (size_t i = n->history_count; i-- > 0;) {
        struct note *note = n->history[i];
        note->y = y;
        if (y + note->height > header && y < height)
            draw_card(n, &canvas, note, pad, scale);
        else
            note->hit_count = 0;
        y += note->height + gap;
    }
    if (!n->history_count) {
        const char *empty = "No notifications";
        int w = desk_text_width(n->fonts[0], empty, strlen(empty));
        desk_text_draw(n->fonts[0], &canvas, (width - w) / 2, header + 3 * pad + metrics.ascent, empty,
                       strlen(empty), color(n, DESK_MUTED));
    }

    /* The header over the list's top, then the edges over everything. */
    desk_canvas_fill(&canvas, 0, 0, width, header, color(n, DESK_BACKGROUND));
    desk_canvas_fill(&canvas, 0, header - border / 2 - 1, width, border > 1 ? border / 2 + 1 : 1,
                     color(n, DESK_BORDER_INACTIVE));
    const char *title = "Notifications";
    desk_text_draw(n->fonts[STYLE_BOLD], &canvas, pad + border, pad + (button_height - metrics.height) / 2 + metrics.ascent,
                   title, strlen(title), color(n, DESK_FOREGROUND));
    int x = width - pad - border;
    for (int b = 0; b < PANEL_BUTTONS; ++b) {
        const char *label = panel_labels[b];
        int w = desk_text_width(n->fonts[0], label, strlen(label)) + px(16, scale);
        x -= w;
        bool on = b == PANEL_DND && n->dnd;
        bool hover = n->hover_panel == b;
        uint32_t fill = on ? color(n, DESK_ACCENT)
                      : hover ? color(n, DESK_SELECTION_BACKGROUND)
                              : (0x1f000000u | n->palette.rgb[DESK_FOREGROUND]);
        uint32_t ink = on ? color(n, DESK_BACKGROUND)
                     : hover ? color(n, DESK_SELECTION_FOREGROUND)
                             : color(n, DESK_FOREGROUND);
        desk_canvas_fill(&canvas, x, pad, w, button_height, fill);
        desk_text_draw(n->fonts[0], &canvas, x + px(8, scale), pad + (button_height - metrics.height) / 2 + metrics.ascent,
                       label, strlen(label), ink);
        n->panel_hits[b] = (struct hit){x, pad, w, button_height, HIT_PANEL, b};
        x -= px(6, scale);
    }
    uint32_t edge = color(n, DESK_BORDER_ACTIVE);
    desk_canvas_fill(&canvas, 0, 0, width, border, edge);
    desk_canvas_fill(&canvas, 0, height - border, width, border, edge);
    desk_canvas_fill(&canvas, 0, 0, border, height, edge);
    desk_canvas_fill(&canvas, width - border, 0, border, height, edge);
    desk_window_commit(window, buffer);
    cursor_update(n);
}

static void panel_close_event(void *data, DeskWindow *window)
{
    (void)window;
    struct notify *n = data;
    n->panel_closed = true;
}

static const DeskWindowListener panel_listener = {
    .draw = panel_draw,
    .close = panel_close_event,
};

static void panel_close(struct notify *n)
{
    if (!n->panel_open)
        return;
    if (n->panel.fraction)
        n->last_fraction = n->panel.fraction;
    n->last_buffer_scale = n->panel.buffer_scale;
    if (n->keyboard_focus == n->panel.surface)
        n->keyboard_focus = NULL;
    desk_window_close(&n->panel);
    n->panel_open = false;
    n->pointer_panel = false;
    n->hover_panel = -1;
    n->hover_id = n->press_id = 0;
    for (size_t i = 0; i < n->history_count; ++i)
        n->history[i]->hit_count = 0;
}

/* Open the panel on the focused output, on the top layer so new cards still
   pop up over it. It takes the keyboard when clicked (for Escape), and
   closes when the keyboard moves on. Opening it marks everything read. */
static void panel_show(struct notify *n)
{
    if (n->panel_open)
        return;
    bool right = corner_right(n);
    int margin = n->config.margin;
    DeskLayerConfig config = {
        .layer = ZWLR_LAYER_SHELL_V1_LAYER_TOP,
        .anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                  (right ? ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT : ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT),
        .width = n->config.width + 2 * PANEL_PADDING,
        .height = 0,
        .margin_top = margin,
        .margin_bottom = margin,
        .margin_right = right ? margin : 0,
        .margin_left = right ? 0 : margin,
        .exclusive_zone = 0,
        .keyboard = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND,
    };
    if (!desk_layer_open(&n->panel, &n->globals, n->layer_shell, NULL, "notify-history", &config, &panel_listener,
                         n)) {
        fprintf(stderr, "notify: can't create the history panel\n");
        return;
    }
    n->panel.fraction = n->last_fraction;
    n->panel.buffer_scale = n->last_buffer_scale;
    n->panel_open = true;
    n->panel_scroll = 0;
    n->hover_panel = -1;
    for (size_t i = 0; i < n->history_count; ++i)
        n->history[i]->unread = false;
    unread_sync(n);
}

/* Actions */

static void open_link(const char *url)
{
    char *argv[] = {"xdg-open", (char *)url, NULL};
    int error = desk_spawn(argv, NULL, NULL);
    if (error)
        fprintf(stderr, "notify: can't run xdg-open: %s\n", strerror(error));
}

static void invoke(struct notify *n, struct note *note, const char *key)
{
    sd_bus_emit_signal(n->bus, NOTIFY_PATH, NOTIFY_INTERFACE, "ActionInvoked", "us", note->id, key);
    if (!note->resident)
        note_close(n, note, CLOSE_INVOKED, true);
}

/* A click on the panel: its header's buttons, or an entry. An entry's
   default action or button runs (if its sender still listens) and the entry
   goes; a middle or right click removes it; links open. */
static void panel_click(struct notify *n, struct note *note, uint32_t button, int kind, int index)
{
    if (kind == HIT_PANEL) {
        if (button != BTN_LEFT)
            return;
        if (index == PANEL_CLOSE)
            n->panel_closed = true;
        else if (index == PANEL_CLEAR)
            history_clear(n);
        else if (index == PANEL_DND)
            set_dnd(n, !n->dnd);
        return;
    }
    if (!note)
        return;
    if (button == BTN_MIDDLE || button == BTN_RIGHT) {
        history_remove(n, note, CLOSE_DISMISSED);
        return;
    }
    if (button != BTN_LEFT)
        return;
    if (kind == HIT_LINK && index >= 0 && (size_t)index < note->body.link_count) {
        open_link(note->body.links[index]);
        return;
    }
    const char *key = kind == HIT_ACTION && index >= 0 && (size_t)index < note->button_count ? note->buttons[index].key
                    : note->has_default ? "default"
                                        : NULL;
    if (key && !note->closed_sent) {
        sd_bus_emit_signal(n->bus, NOTIFY_PATH, NOTIFY_INTERFACE, "ActionInvoked", "us", note->id, key);
        history_remove(n, note, CLOSE_INVOKED);
    }
}

static void click(struct notify *n, struct note *note, uint32_t button, int kind, int index)
{
    if (button == BTN_RIGHT) {
        for (size_t i = 0; i < n->count;) {
            if (n->notes[i]->shown)
                note_close(n, n->notes[i], CLOSE_DISMISSED, false);
            else
                ++i;
        }
        promote(n);
        stack_update(n);
        timer_arm(n);
        return;
    }
    if (button == BTN_LEFT && kind == HIT_LINK && index >= 0 && (size_t)index < note->body.link_count) {
        open_link(note->body.links[index]);
        return;
    }
    if (button == BTN_LEFT && kind == HIT_ACTION && index >= 0 && (size_t)index < note->button_count) {
        invoke(n, note, note->buttons[index].key);
        return;
    }
    if (button == BTN_LEFT && note->has_default) {
        invoke(n, note, "default");
        return;
    }
    note_close(n, note, CLOSE_DISMISSED, true);
}

/* D-Bus */

struct hints {
    int urgency;
    bool resident, transient;
    struct icon image_data, icon_data; /* image-data (or image_data), and the old icon_data. */
    char *image_path, *desktop_entry;
    bool has_value, muted;
    int64_t value;
    char *sync; /* x-canonical-private-synchronous and its kin: the OSD's tag. */
};

static void hints_free(struct hints *hints)
{
    icon_free(&hints->image_data);
    icon_free(&hints->icon_data);
    free(hints->image_path);
    free(hints->desktop_entry);
    free(hints->sync);
}

static int read_number(sd_bus_message *m, const char *type, int64_t *value)
{
    int r;
    switch (type[0]) {
    case 'y': {
        uint8_t v;
        r = sd_bus_message_read_basic(m, 'y', &v);
        *value = v;
        return r;
    }
    case 'b': {
        int v;
        r = sd_bus_message_read_basic(m, 'b', &v);
        *value = v;
        return r;
    }
    case 'n': {
        int16_t v;
        r = sd_bus_message_read_basic(m, 'n', &v);
        *value = v;
        return r;
    }
    case 'q': {
        uint16_t v;
        r = sd_bus_message_read_basic(m, 'q', &v);
        *value = v;
        return r;
    }
    case 'i': {
        int32_t v;
        r = sd_bus_message_read_basic(m, 'i', &v);
        *value = v;
        return r;
    }
    case 'u': {
        uint32_t v;
        r = sd_bus_message_read_basic(m, 'u', &v);
        *value = v;
        return r;
    }
    case 'x': {
        int64_t v;
        r = sd_bus_message_read_basic(m, 'x', &v);
        *value = v;
        return r;
    }
    case 't': {
        uint64_t v;
        r = sd_bus_message_read_basic(m, 't', &v);
        *value = v > INT64_MAX ? INT64_MAX : (int64_t)v;
        return r;
    }
    default:
        return 0;
    }
}

static bool is_number(const char *type)
{
    return type[0] && !type[1] && strchr("ybnqiuxt", type[0]);
}

static int read_image(sd_bus_message *m, struct icon *icon)
{
    int32_t width, height, stride, bits, channels;
    int alpha;
    const void *data;
    size_t size;
    int r = sd_bus_message_enter_container(m, 'r', "iiibiiay");
    if (r < 0)
        return r;
    r = sd_bus_message_read(m, "iiibii", &width, &height, &stride, &alpha, &bits, &channels);
    if (r < 0)
        return r;
    r = sd_bus_message_read_array(m, 'y', &data, &size);
    if (r < 0)
        return r;
    icon_free(icon);
    icon_from_data(icon, width, height, stride, alpha, bits, channels, data, size);
    return sd_bus_message_exit_container(m);
}

/* Read one hint's value, inside its variant. */
static int read_hint(sd_bus_message *m, const char *key, const char *type, struct hints *hints)
{
    int64_t number;
    const char *text;
    if (strcmp(key, "urgency") == 0 && is_number(type)) {
        int r = read_number(m, type, &number);
        if (r >= 0)
            hints->urgency = number <= 0 ? URGENCY_LOW : number >= 2 ? URGENCY_CRITICAL : URGENCY_NORMAL;
        return r;
    }
    if ((strcmp(key, "resident") == 0 || strcmp(key, "transient") == 0) && is_number(type)) {
        int r = read_number(m, type, &number);
        if (r >= 0)
            *(key[0] == 'r' ? &hints->resident : &hints->transient) = number != 0;
        return r;
    }
    if (strcmp(key, "value") == 0 && is_number(type)) {
        int r = read_number(m, type, &hints->value);
        if (r >= 0)
            hints->has_value = true;
        return r;
    }
    if (strcmp(key, "muted") == 0 && is_number(type)) {
        int r = read_number(m, type, &number);
        if (r >= 0)
            hints->muted = number != 0;
        return r;
    }
    if ((strcmp(key, "x-canonical-private-synchronous") == 0 || strcmp(key, "synchronous") == 0 ||
         strcmp(key, "private-synchronous") == 0 || strcmp(key, "x-dunst-stack-tag") == 0) &&
        strcmp(type, "s") == 0) {
        int r = sd_bus_message_read_basic(m, 's', &text);
        if (r < 0)
            return r;
        free(hints->sync);
        hints->sync = clean(text, MAX_TAG - 1, false);
        return r;
    }
    if ((strcmp(key, "image-data") == 0 || strcmp(key, "image_data") == 0) && strcmp(type, "(iiibiiay)") == 0)
        return read_image(m, &hints->image_data);
    if (strcmp(key, "icon_data") == 0 && strcmp(type, "(iiibiiay)") == 0)
        return read_image(m, &hints->icon_data);
    if ((strcmp(key, "image-path") == 0 || strcmp(key, "image_path") == 0 || strcmp(key, "desktop-entry") == 0) &&
        strcmp(type, "s") == 0) {
        int r = sd_bus_message_read_basic(m, 's', &text);
        if (r < 0)
            return r;
        char **slot = key[0] == 'd' ? &hints->desktop_entry : &hints->image_path;
        free(*slot);
        *slot = clean(text, MAX_PATH_BYTES, false);
        return r;
    }
    /* category, sound-file, sound-name, suppress-sound, x-* and the rest. */
    return sd_bus_message_skip(m, type);
}

static int read_hints(sd_bus_message *m, struct hints *hints)
{
    int r = sd_bus_message_enter_container(m, 'a', "{sv}");
    if (r < 0)
        return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char *key, *type;
        char kind;
        if ((r = sd_bus_message_read_basic(m, 's', &key)) < 0)
            return r;
        if ((r = sd_bus_message_peek_type(m, &kind, &type)) < 0)
            return r;
        if ((r = sd_bus_message_enter_container(m, 'v', type)) < 0)
            return r;
        if ((r = read_hint(m, key, type, hints)) < 0)
            return r;
        if ((r = sd_bus_message_exit_container(m)) < 0)
            return r;
        if ((r = sd_bus_message_exit_container(m)) < 0)
            return r;
    }
    if (r < 0)
        return r;
    return sd_bus_message_exit_container(m);
}

/* The Name of a desktop entry, for a sender that gave no app name. */
static const char *desktop_name(struct notify *n, const char *entry)
{
    if (!n->apps_loaded) {
        n->apps_loaded = true;
        desk_apps_load(&n->apps);
    }
    char id[MAX_PATH_BYTES + 16];
    snprintf(id, sizeof id, "%s.desktop", entry);
    const DeskApp *app = desk_app_find(&n->apps, id);
    return app && app->name ? app->name : NULL;
}

/* Fill a new or replaced note from the call. Return false when memory runs out. */
static bool note_fill(struct notify *n, struct note *note, const char *app, const char *icon, const char *summary,
                      const char *body, char **actions, struct hints *hints, int32_t timeout)
{
    if (!app[0] && hints->desktop_entry) {
        const char *name = desktop_name(n, hints->desktop_entry);
        if (name)
            app = name;
    }
    note->app = clean(app, MAX_APP, false);
    char *summary_text = clean(summary, MAX_SUMMARY, false);
    char *body_text = clean(body, MAX_BODY, true);
    bool ok = note->app && summary_text && body_text &&
              rich_append(&note->summary, summary_text, strlen(summary_text), 0, -1) &&
              parse_markup(&note->body, body_text);
    free(summary_text);
    free(body_text);
    if (!ok)
        return false;
    rich_trim(&note->summary);
    rich_trim(&note->body);

    for (size_t i = 0; actions && actions[i] && actions[i + 1]; i += 2) {
        if (strcmp(actions[i], "default") == 0) {
            note->has_default = true;
            continue;
        }
        if (note->button_count == MAX_BUTTONS || !actions[i + 1][0])
            continue;
        struct action *action = &note->buttons[note->button_count];
        action->key = strdup(actions[i]);
        action->label = clean(actions[i + 1], MAX_LABEL, false);
        if (!action->key || !action->label) {
            free(action->key);
            free(action->label);
            return false;
        }
        ++note->button_count;
    }

    note->urgency = hints->urgency;
    note->resident = hints->resident;
    note->transient = hints->transient;
    note->timeout = timeout < -1 ? -1 : timeout;

    /* The spec's order: image-data, image-path, the icon argument, icon_data. */
    if (hints->image_data.pixels) {
        note->image = hints->image_data;
        hints->image_data = (struct icon){0};
    } else {
        const char *names[] = {hints->image_path, icon};
        for (size_t i = 0; i < 2 && !note->image.pixels && !note->glyph; ++i) {
            if (!names[i] || !names[i][0])
                continue;
            char *path = icon_path(names[i]);
            if (path) {
                icon_from_file(&note->image, path);
                free(path);
            } else if (!strchr(names[i], '/')) {
                note->glyph = glyph_for(names[i]);
                if (!note->glyph && !note->letter) {
                    const char *source = note->app[0] ? note->app : names[i];
                    note->letter = desk_utf8_next(&source, source + strlen(source));
                    if (note->letter < 0x80)
                        note->letter = (uint32_t)toupper((int)note->letter);
                }
            }
        }
        if (!note->image.pixels && !note->glyph && hints->icon_data.pixels) {
            note->image = hints->icon_data;
            hints->icon_data = (struct icon){0};
        }
        if (note->image.pixels || note->glyph)
            note->letter = 0;
    }
    return true;
}

static int method_notify(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct notify *n = data;
    const char *app, *icon, *summary, *body;
    uint32_t replaces;
    char **actions = NULL;
    struct hints hints = {.urgency = URGENCY_NORMAL};
    int32_t timeout;
    int r = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &summary, &body);
    if (r >= 0)
        r = sd_bus_message_read_strv(m, &actions);
    if (r >= 0)
        r = read_hints(m, &hints);
    if (r >= 0)
        r = sd_bus_message_read_basic(m, 'i', &timeout);
    if (r >= 0 && hints.has_value) {
        uint32_t id = osd_notify(n, icon, replaces, hints.sync, hints.value, hints.muted, timeout);
        hints_free(&hints);
        for (size_t i = 0; actions && actions[i]; ++i)
            free(actions[i]);
        free(actions);
        return sd_bus_reply_method_return(m, "u", id);
    }
    if (r >= 0 && !n->config.popups) {
        /* Cards are off: answer with an ID, then close it as dismissed so
           the sender doesn't wait on it. Nothing goes to history. */
        hints_free(&hints);
        for (size_t i = 0; actions && actions[i]; ++i)
            free(actions[i]);
        free(actions);
        uint32_t id = next_id(n);
        r = sd_bus_reply_method_return(m, "u", id);
        emit_closed(n, id, CLOSE_DISMISSED);
        return r;
    }
    struct note *note = NULL;
    if (r >= 0) {
        note = calloc(1, sizeof *note);
        if (!note || !note_fill(n, note, app, icon, summary, body, actions, &hints, timeout))
            r = -ENOMEM;
    }
    hints_free(&hints);
    for (size_t i = 0; actions && actions[i]; ++i)
        free(actions[i]);
    free(actions);
    if (r < 0) {
        if (note)
            note_free(note);
        return r;
    }

    note->received = time(NULL);
    struct note *old = replaces ? note_find(n, replaces) : NULL;
    struct note *kept = replaces && !old ? history_find(n, replaces) : NULL;
    uint32_t reuse = 0;
    if (kept && !kept->closed_sent) {
        /* Replacing one in history brings it back under its own ID. */
        reuse = kept->id;
        kept->closed_sent = true; /* No signal: it lives on as the new one. */
        history_remove(n, kept, CLOSE_DISMISSED);
    }
    if (!old && n->dnd && note->urgency != URGENCY_CRITICAL) {
        /* Do not disturb: straight to history. */
        note->id = reuse ? reuse : next_id(n);
        uint32_t id = note->id;
        history_add(n, note, true);
        return sd_bus_reply_method_return(m, "u", id);
    }
    if (old) {
        /* Replaced in place: same ID, same place in the stack. */
        note->id = old->id;
        note->shown = old->shown;
        note->seq = old->seq;
        for (size_t i = 0; i < n->count; ++i)
            if (n->notes[i] == old)
                n->notes[i] = note;
        if (n->hover_id == old->id)
            n->hover_id = 0;
        note_free(old);
        if (note->shown) {
            note_start_timer(n, note);
            if (n->paused)
                note->remaining = note_timeout(n, note);
        }
    } else {
        struct note **notes = grow(n->notes, &n->capacity, n->count + 1, sizeof *notes);
        if (!notes) {
            note_free(note);
            return -ENOMEM;
        }
        n->notes = notes;
        note->id = reuse ? reuse : next_id(n);
        n->notes[n->count++] = note;
        promote(n);
        /* A flood is bounded: the oldest waiting ones go to history. */
        size_t waiting = n->count - shown_count(n);
        for (size_t i = 0; waiting > MAX_WAITING && i < n->count;) {
            if (!n->notes[i]->shown && n->notes[i] != note) {
                note_close(n, n->notes[i], CLOSE_UNDEFINED, false);
                --waiting;
            } else {
                ++i;
            }
        }
        if (n->paused && note->shown)
            note->remaining = note_timeout(n, note);
    }
    uint32_t id = note->id;
    stack_update(n);
    timer_arm(n);
    return sd_bus_reply_method_return(m, "u", id);
}

static int method_close(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct notify *n = data;
    uint32_t id;
    int r = sd_bus_message_read_basic(m, 'u', &id);
    if (r < 0)
        return r;
    struct note *note = note_find(n, id), *kept = note ? NULL : history_find(n, id);
    if (note)
        note_close(n, note, CLOSE_CALLED, true);
    else if (kept)
        history_remove(n, kept, CLOSE_CALLED);
    else if (n->osd.active && n->osd.id == id) {
        n->osd.active = false;
        emit_closed(n, id, CLOSE_CALLED);
        osd_update(n);
        timer_arm(n);
    }
    return sd_bus_reply_method_return(m, "");
}

static int method_capabilities(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data;
    (void)error;
    sd_bus_message *reply;
    int r = sd_bus_message_new_method_return(m, &reply);
    if (r < 0)
        return r;
    r = sd_bus_message_append(reply, "as", 6, "body", "body-markup", "body-hyperlinks", "actions", "icon-static",
                              "persistence");
    if (r >= 0)
        r = sd_bus_send(NULL, reply, NULL);
    sd_bus_message_unref(reply);
    return r;
}

static int method_information(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data;
    (void)error;
    return sd_bus_reply_method_return(m, "ssss", "notify", "desktop", NOTIFY_VERSION, NOTIFY_SPEC_VERSION);
}

static const sd_bus_vtable notify_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", method_notify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", method_close, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetCapabilities", "", "as", method_capabilities, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", method_information, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_SIGNAL("ActionInvoked", "us", 0),
    SD_BUS_VTABLE_END,
};

/* org.desk.Notify: the unread count and do not disturb for bar, and the
   panel and DND for the command line. */

static int property_unread(sd_bus *bus, const char *path, const char *interface, const char *property,
                           sd_bus_message *reply, void *data, sd_bus_error *error)
{
    (void)bus;
    (void)path;
    (void)interface;
    (void)property;
    (void)error;
    struct notify *n = data;
    return sd_bus_message_append(reply, "u", n->unread);
}

static int property_dnd(sd_bus *bus, const char *path, const char *interface, const char *property,
                        sd_bus_message *reply, void *data, sd_bus_error *error)
{
    (void)bus;
    (void)path;
    (void)interface;
    (void)property;
    (void)error;
    struct notify *n = data;
    return sd_bus_message_append(reply, "b", (int)n->dnd);
}

static int method_set_dnd(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct notify *n = data;
    int on;
    int r = sd_bus_message_read_basic(m, 'b', &on);
    if (r < 0)
        return r;
    set_dnd(n, on);
    return sd_bus_reply_method_return(m, "b", (int)n->dnd);
}

static int method_toggle_dnd(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct notify *n = data;
    set_dnd(n, !n->dnd);
    return sd_bus_reply_method_return(m, "b", (int)n->dnd);
}

static int method_toggle_history(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct notify *n = data;
    if (n->panel_open)
        panel_close(n);
    else
        panel_show(n);
    return sd_bus_reply_method_return(m, "b", (int)n->panel_open);
}

static int method_clear(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct notify *n = data;
    history_clear(n);
    return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable desk_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Unread", "u", property_unread, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("Dnd", "b", property_dnd, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_METHOD("SetDnd", "b", "b", method_set_dnd, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ToggleDnd", "", "b", method_toggle_dnd, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ToggleHistory", "", "b", method_toggle_history, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Clear", "", "", method_clear, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

/* Wayland input */

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface,
                          wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    struct notify *n = data;
    bool stack = n->stack_open && surface == n->stack.surface;
    bool panel = n->panel_open && surface == n->panel.surface;
    if (!stack && !panel)
        return;
    n->pointer_in = stack;
    n->pointer_panel = panel;
    n->pointer_serial = serial;
    n->pointer_x = wl_fixed_to_double(x);
    n->pointer_y = wl_fixed_to_double(y);
    n->cursor_shape = UINT32_MAX;
    if (stack)
        pause_timers(n, true);
    cursor_update(n);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface)
{
    (void)pointer;
    (void)serial;
    (void)surface;
    struct notify *n = data;
    if (n->pointer_panel) {
        n->pointer_panel = false;
        n->press_id = 0;
        n->hover_id = 0;
        n->hover_panel = -1;
        panel_redraw(n);
    }
    if (!n->pointer_in)
        return;
    n->pointer_in = false;
    n->press_id = 0;
    pause_timers(n, false);
    if (n->hover_id && n->stack_open) {
        n->hover_id = 0;
        desk_window_redraw(&n->stack);
    }
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    (void)time;
    struct notify *n = data;
    DeskWindow *window = pointer_window(n);
    if (!window)
        return;
    n->pointer_x = wl_fixed_to_double(x);
    n->pointer_y = wl_fixed_to_double(y);
    int kind, index;
    struct note *note = hit_test(n, &kind, &index);
    uint32_t id = note ? note->id : 0;
    int panel_button = kind == HIT_PANEL ? index : -1;
    if (id != n->hover_id || kind != n->hover_kind || index != n->hover_index || panel_button != n->hover_panel) {
        bool button_changed = n->hover_kind == HIT_ACTION || kind == HIT_ACTION || panel_button != n->hover_panel;
        n->hover_id = id;
        n->hover_kind = kind;
        n->hover_index = index;
        n->hover_panel = panel_button;
        if (button_changed)
            desk_window_redraw(window);
    }
    cursor_update(n);
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t state)
{
    (void)pointer;
    (void)serial;
    (void)time;
    struct notify *n = data;
    if (!pointer_window(n))
        return;
    int kind, index;
    struct note *note = hit_test(n, &kind, &index);
    uint32_t id = note ? note->id : 0;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        n->press_id = id;
        n->press_button = button;
        n->press_kind = kind;
        n->press_index = index;
        return;
    }
    /* A click happens on release over what was pressed. */
    bool same = id == n->press_id && button == n->press_button && kind == n->press_kind && index == n->press_index;
    n->press_id = 0;
    if (!same)
        return;
    if (n->pointer_panel)
        panel_click(n, note, button, kind, index);
    else if (note)
        click(n, note, button, kind, index);
}

/* The wheel scrolls the panel. */
static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis, wl_fixed_t value)
{
    (void)pointer;
    (void)time;
    struct notify *n = data;
    if (!n->pointer_panel || axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
        return;
    n->panel_scroll += wl_fixed_to_double(value) * 2;
    panel_redraw(n);
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
    (void)data;
    (void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source)
{
    (void)data;
    (void)pointer;
    (void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis)
{
    (void)data;
    (void)pointer;
    (void)time;
    (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t discrete)
{
    (void)data;
    (void)pointer;
    (void)axis;
    (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
    .frame = pointer_frame,
    .axis_source = pointer_axis_source,
    .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete,
};

/* The keyboard only matters to the panel: Escape closes it, and so does the
   keyboard moving elsewhere (a click on another window). No keymap is
   needed for Escape's key code. */

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard, uint32_t format, int32_t fd, uint32_t size)
{
    (void)data;
    (void)keyboard;
    (void)format;
    (void)size;
    close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface,
                           struct wl_array *keys)
{
    (void)keyboard;
    (void)serial;
    (void)keys;
    struct notify *n = data;
    n->keyboard_focus = surface;
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface)
{
    (void)keyboard;
    (void)serial;
    struct notify *n = data;
    if (n->panel_open && surface == n->panel.surface && n->keyboard_focus == surface)
        n->panel_closed = true;
    n->keyboard_focus = NULL;
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t time, uint32_t key,
                         uint32_t state)
{
    (void)keyboard;
    (void)serial;
    (void)time;
    struct notify *n = data;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED && key == KEY_ESC && n->panel_open &&
        n->keyboard_focus == n->panel.surface)
        n->panel_closed = true;
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t depressed,
                               uint32_t latched, uint32_t locked, uint32_t group)
{
    (void)data;
    (void)keyboard;
    (void)serial;
    (void)depressed;
    (void)latched;
    (void)locked;
    (void)group;
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard, int32_t rate, int32_t delay)
{
    (void)data;
    (void)keyboard;
    (void)rate;
    (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t capabilities)
{
    struct notify *n = data;
    bool has_keyboard = capabilities & WL_SEAT_CAPABILITY_KEYBOARD;
    if (has_keyboard && !n->keyboard) {
        n->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(n->keyboard, &keyboard_listener, n);
    } else if (!has_keyboard && n->keyboard) {
        wl_keyboard_release(n->keyboard);
        n->keyboard = NULL;
        n->keyboard_focus = NULL;
    }
    bool has_pointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
    if (has_pointer && !n->pointer) {
        n->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(n->pointer, &pointer_listener, n);
        if (n->cursor_manager)
            n->cursor = wp_cursor_shape_manager_v1_get_pointer(n->cursor_manager, n->pointer);
    } else if (!has_pointer && n->pointer) {
        if (n->cursor)
            wp_cursor_shape_device_v1_destroy(n->cursor);
        n->cursor = NULL;
        wl_pointer_release(n->pointer);
        n->pointer = NULL;
        n->pointer_in = false;
        pause_timers(n, false);
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)data;
    (void)seat;
    (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                            uint32_t version)
{
    struct notify *n = data;
    if (desk_globals_bind(&n->globals, registry, name, interface, version))
        return;
    if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0 && !n->layer_shell) {
        /* Version 4 adds on-demand keyboard focus, for the panel. */
        n->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
    } else if (strcmp(interface, wl_seat_interface.name) == 0 && !n->seat) {
        n->seat = wl_registry_bind(registry, name, &wl_seat_interface, version < 5 ? version : 5);
        wl_seat_add_listener(n->seat, &seat_listener, n);
    } else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0 && !n->cursor_manager) {
        n->cursor_manager = wl_registry_bind(registry, name, &wp_cursor_shape_manager_v1_interface, 1);
    }
}

static void registry_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_remove,
};

/* Config loading */

struct config_parse {
    struct config *config;
    const char *path;
};

static int name_index(const char *text, const char *const *names, int count)
{
    for (int i = 0; i < count; ++i)
        if (strcmp(text, names[i]) == 0)
            return i;
    return -1;
}

static void config_entry(void *data, const char *section, const char *key, const char *value, int line)
{
    struct config_parse *parse = data;
    struct config *c = parse->config;
    if (!key) {
        fprintf(stderr, "notify: %s:%d: expected key = value\n", parse->path, line);
        return;
    }
    const struct {
        const char *section, *key;
        int *field;
        int min, max;
    } numbers[] = {
        {"popup", "width", &c->width, 200, 1200},
        {"popup", "margin", &c->margin, 0, 500},
        {"popup", "gap", &c->gap, 0, 100},
        {"popup", "max_visible", &c->max_visible, 1, MAX_VISIBLE_LIMIT},
        {"popup", "timeout", &c->timeout, 500, 600000},
        {"popup", "max_body_lines", &c->body_lines, 1, MAX_BODY_LINES},
        {"osd", "width", &c->osd_width, 150, 1000},
        {"osd", "timeout", &c->osd_timeout, 300, 10000},
        {"font", "size", &c->font_size, 6, 48},
        {"history", "size", &c->history_size, 0, MAX_HISTORY},
    };
    for (size_t i = 0; i < sizeof numbers / sizeof *numbers; ++i) {
        if (strcmp(section, numbers[i].section) != 0 || strcmp(key, numbers[i].key) != 0)
            continue;
        char *end;
        errno = 0;
        long v = strtol(value, &end, 10);
        if (errno || end == value || *end || v < numbers[i].min || v > numbers[i].max)
            fprintf(stderr, "notify: %s:%d: %s must be a whole number from %d to %d\n", parse->path, line, key,
                    numbers[i].min, numbers[i].max);
        else
            *numbers[i].field = (int)v;
        return;
    }
    if (strcmp(section, "popup") == 0 && strcmp(key, "enabled") == 0) {
        if (!desk_parse_bool(value, &c->popups))
            fprintf(stderr, "notify: %s:%d: enabled is true or false\n", parse->path, line);
    } else if (strcmp(section, "popup") == 0 && strcmp(key, "corner") == 0) {
        int index = name_index(value, corner_names, 4);
        if (index < 0)
            fprintf(stderr, "notify: %s:%d: corner is top-left, top-right, bottom-left or bottom-right\n",
                    parse->path, line);
        else
            c->corner = index;
    } else if (strcmp(section, "osd") == 0 && strcmp(key, "position") == 0) {
        int index = name_index(value, osd_position_names, 3);
        if (index < 0)
            fprintf(stderr, "notify: %s:%d: position is top, center or bottom\n", parse->path, line);
        else
            c->osd_position = index;
    } else if (strcmp(section, "font") == 0 && strcmp(key, "family") == 0) {
        if (!value[0] || strlen(value) >= sizeof c->family)
            fprintf(stderr, "notify: %s:%d: family must be a fontconfig name\n", parse->path, line);
        else
            strcpy(c->family, value);
    } else {
        fprintf(stderr, "notify: %s:%d: unknown key %s in [%s]\n", parse->path, line, key, section);
    }
}

/* The config file, written with the defaults when there's none. */
static void config_load(struct notify *n)
{
    struct config config = config_defaults;
    if (n->config_path) {
        int error = desk_write_default(n->config_path, default_config, sizeof default_config);
        if (error && error != EEXIST)
            fprintf(stderr, "notify: can't write %s: %s\n", n->config_path, strerror(error));
        struct config_parse parse = {&config, n->config_path};
        error = desk_ini_load(n->config_path, config_entry, &parse);
        if (error && error != ENOENT)
            fprintf(stderr, "notify: can't read %s: %s\n", n->config_path, strerror(error));
    }
    n->config = config;
}

/* After the config changed: new fonts if they changed, and every surface
   reopened in its new place and size. */
static void config_reload(struct notify *n)
{
    struct config old = n->config;
    config_load(n);
    if (memcmp(&old, &n->config, sizeof old) == 0)
        return;
    if (strcmp(old.family, n->config.family) != 0 || old.font_size != n->config.font_size)
        fonts_close(n);
    bool panel = n->panel_open;
    stack_close(n);
    osd_window_close(n);
    panel_close(n);
    history_trim(n);
    unread_sync(n);
    promote(n);
    stack_update(n);
    osd_update(n);
    if (panel)
        panel_show(n);
    timer_arm(n);
}

/* The daemon */

static int bus_owner(sd_bus *bus, char *out, size_t size)
{
    sd_bus_creds *creds = NULL;
    int r = sd_bus_get_name_creds(bus, NOTIFY_NAME, SD_BUS_CREDS_PID | SD_BUS_CREDS_COMM | SD_BUS_CREDS_AUGMENT,
                                  &creds);
    if (r < 0)
        return r;
    const char *comm = NULL;
    pid_t pid = 0;
    sd_bus_creds_get_comm(creds, &comm);
    sd_bus_creds_get_pid(creds, &pid);
    snprintf(out, size, "%s (pid %d)", comm ? comm : "another process", (int)pid);
    sd_bus_creds_unref(creds);
    return 0;
}

static bool daemon_setup(struct notify *n)
{
    int r = sd_bus_open_user(&n->bus);
    if (r < 0) {
        fprintf(stderr, "notify: can't connect to the session bus: %s\n", strerror(-r));
        return false;
    }
    r = sd_bus_add_object_vtable(n->bus, NULL, NOTIFY_PATH, NOTIFY_INTERFACE, notify_vtable, n);
    if (r >= 0)
        r = sd_bus_add_object_vtable(n->bus, NULL, DESK_NOTIFY_PATH, DESK_NOTIFY_INTERFACE, desk_vtable, n);
    if (r < 0) {
        fprintf(stderr, "notify: can't export its objects: %s\n", strerror(-r));
        return false;
    }

    n->display = wl_display_connect(NULL);
    if (!n->display) {
        fprintf(stderr, "notify: can't connect to the Wayland compositor\n");
        return false;
    }
    n->registry = wl_display_get_registry(n->display);
    wl_registry_add_listener(n->registry, &registry_listener, n);
    if (wl_display_roundtrip(n->display) < 0 || wl_display_roundtrip(n->display) < 0) {
        fprintf(stderr, "notify: can't read the Wayland registry\n");
        return false;
    }
    const char *missing = desk_globals_missing(&n->globals);
    if (!missing && !n->layer_shell)
        missing = zwlr_layer_shell_v1_interface.name;
    if (missing) {
        fprintf(stderr, "notify: the compositor has no %s\n", missing);
        return false;
    }

    n->timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGHUP);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    n->signal_fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (n->timer_fd < 0 || n->signal_fd < 0) {
        fprintf(stderr, "notify: %s\n", strerror(errno));
        return false;
    }
    signal(SIGCHLD, SIG_IGN); /* xdg-open children. */
    signal(SIGPIPE, SIG_IGN);

    n->config_path = desk_config_path("notify");
    config_load(n);
    if (n->config_path)
        desk_watch_open(&n->config_watch, n->config_path);
    n->state_path = state_path();
    if (n->state_path)
        desk_ini_load(n->state_path, state_entry, n);

    palette_defaults(&n->palette);
    n->palette_path = desk_palette_path();
    if (n->palette_path) {
        palette_reload(n);
        desk_watch_open(&n->palette_watch, n->palette_path);
    }
    if (!fonts_at(n, 1))
        return false;

    /* Last, so a second daemon fails before taking anything. */
    r = sd_bus_request_name(n->bus, NOTIFY_NAME, 0);
    if (r < 0) {
        char owner[128];
        if (r == -EEXIST && bus_owner(n->bus, owner, sizeof owner) == 0)
            fprintf(stderr, "notify: %s is already served by %s\n", NOTIFY_NAME, owner);
        else
            fprintf(stderr, "notify: can't own %s: %s\n", NOTIFY_NAME, strerror(-r));
        return false;
    }
    return true;
}

static void daemon_loop(struct notify *n)
{
    while (!n->quit) {
        int r;
        while ((r = sd_bus_process(n->bus, NULL)) > 0)
            ;
        if (r < 0) {
            fprintf(stderr, "notify: lost the session bus: %s\n", strerror(-r));
            n->exit_status = EXIT_FAILED;
            break;
        }
        if (n->stack_closed) {
            n->stack_closed = false;
            stack_close(n);
            stack_update(n); /* On another output, if any are still shown. */
        }
        if (n->osd_closed) {
            n->osd_closed = false;
            osd_window_close(n);
            osd_update(n);
        }
        if (n->panel_closed) {
            n->panel_closed = false;
            panel_close(n);
        }
        if (n->stack_open)
            desk_window_update(&n->stack);
        if (n->osd_open)
            desk_window_update(&n->osd_window);
        if (n->panel_open)
            desk_window_update(&n->panel);
        if (n->quit)
            break;

        while (wl_display_prepare_read(n->display) != 0)
            wl_display_dispatch_pending(n->display);
        if (wl_display_flush(n->display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(n->display);
            fprintf(stderr, "notify: lost the Wayland compositor\n");
            n->exit_status = EXIT_FAILED;
            break;
        }

        int timeout = -1;
        uint64_t usec;
        if (sd_bus_get_timeout(n->bus, &usec) >= 0 && usec != UINT64_MAX) {
            struct timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            uint64_t now = (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
            timeout = usec <= now ? 0 : (int)((usec - now + 999) / 1000);
        }
        struct pollfd fds[6] = {
            {wl_display_get_fd(n->display), POLLIN, 0},
            {sd_bus_get_fd(n->bus), (short)sd_bus_get_events(n->bus), 0},
            {n->timer_fd, POLLIN, 0},
            {n->signal_fd, POLLIN, 0},
            {n->palette_watch.fd, POLLIN, 0},
            {n->config_watch.fd, POLLIN, 0},
        };
        if (poll(fds, 6, timeout) < 0) {
            wl_display_cancel_read(n->display);
            if (errno == EINTR)
                continue;
            fprintf(stderr, "notify: poll: %s\n", strerror(errno));
            n->exit_status = EXIT_FAILED;
            break;
        }
        if (fds[0].revents & POLLIN) {
            if (wl_display_read_events(n->display) < 0) {
                fprintf(stderr, "notify: lost the Wayland compositor\n");
                n->exit_status = EXIT_FAILED;
                break;
            }
        } else {
            wl_display_cancel_read(n->display);
        }
        if (fds[0].revents & (POLLERR | POLLHUP)) {
            fprintf(stderr, "notify: lost the Wayland compositor\n");
            n->exit_status = EXIT_FAILED;
            break;
        }
        if (wl_display_dispatch_pending(n->display) < 0) {
            fprintf(stderr, "notify: Wayland error: %s\n", strerror(wl_display_get_error(n->display)));
            n->exit_status = EXIT_FAILED;
            break;
        }
        if (fds[2].revents & POLLIN)
            timer_fired(n);
        if (fds[3].revents & POLLIN)
            n->quit = true;
        if (n->palette_watch.fd >= 0 && desk_watch_changed(&n->palette_watch, fds[4].revents)) {
            palette_reload(n);
            if (n->stack_open)
                desk_window_redraw(&n->stack);
            if (n->osd_open)
                desk_window_redraw(&n->osd_window);
            panel_redraw(n);
        }
        if (n->config_watch.fd >= 0 && desk_watch_changed(&n->config_watch, fds[5].revents))
            config_reload(n);
    }
}

static void daemon_finish(struct notify *n)
{
    if (n->bus) {
        /* Tell senders their notifications are gone. */
        while (n->count) {
            struct note *note = n->notes[n->count - 1];
            --n->count;
            emit_closed(n, note->id, CLOSE_UNDEFINED);
            note_free(note);
        }
        if (n->osd.active)
            emit_closed(n, n->osd.id, CLOSE_UNDEFINED);
        n->osd.active = false;
        while (n->history_count) {
            struct note *note = n->history[--n->history_count];
            if (!note->closed_sent)
                emit_closed(n, note->id, CLOSE_UNDEFINED);
            note_free(note);
        }
        sd_bus_flush_close_unref(n->bus);
    }
    free(n->notes);
    free(n->history);
    stack_close(n);
    osd_window_close(n);
    panel_close(n);
    fonts_close(n);
    if (n->cursor)
        wp_cursor_shape_device_v1_destroy(n->cursor);
    if (n->pointer)
        wl_pointer_release(n->pointer);
    if (n->keyboard)
        wl_keyboard_release(n->keyboard);
    if (n->cursor_manager)
        wp_cursor_shape_manager_v1_destroy(n->cursor_manager);
    if (n->seat)
        wl_seat_release(n->seat);
    if (n->layer_shell)
        zwlr_layer_shell_v1_destroy(n->layer_shell);
    desk_globals_finish(&n->globals);
    if (n->registry)
        wl_registry_destroy(n->registry);
    if (n->display)
        wl_display_disconnect(n->display);
    if (n->palette_watch.path)
        desk_watch_close(&n->palette_watch);
    free(n->palette_path);
    if (n->config_watch.path)
        desk_watch_close(&n->config_watch);
    free(n->config_path);
    free(n->state_path);
    if (n->apps_loaded)
        desk_apps_free(&n->apps);
    if (n->timer_fd >= 0)
        close(n->timer_fd);
    if (n->signal_fd >= 0)
        close(n->signal_fd);
}

static int run_daemon(void)
{
    struct notify n = {.last_buffer_scale = 1, .timer_fd = -1, .signal_fd = -1, .exit_status = EXIT_OK,
                       .hover_panel = -1, .config = config_defaults};
    n.palette_watch.fd = -1;
    n.config_watch.fd = -1;
    if (daemon_setup(&n))
        daemon_loop(&n);
    else
        n.exit_status = EXIT_FAILED;
    daemon_finish(&n);
    return n.exit_status;
}

/* The command line: sending, as any application would. */

static void usage(FILE *out)
{
    fputs("usage: notify                 run the notification daemon\n"
          "       notify send [-a APP] [-i ICON] [-u low|normal|critical] [-t MS] [-r ID] SUMMARY [BODY]\n"
          "       notify close ID\n"
          "       notify osd volume|microphone|brightness|KIND PERCENT [--muted]\n"
          "       notify dnd [on|off|toggle]\n"
          "       notify history | clear\n"
          "       notify -v | --version\n",
          out);
}

static bool parse_u32(const char *text, uint32_t *value)
{
    char *end;
    errno = 0;
    unsigned long v = strtoul(text, &end, 10);
    if (errno || end == text || *end || v > UINT32_MAX || text[0] == '-')
        return false;
    *value = (uint32_t)v;
    return true;
}

static int client_bus(sd_bus **bus)
{
    int r = sd_bus_open_user(bus);
    if (r < 0) {
        fprintf(stderr, "notify: can't connect to the session bus: %s\n", strerror(-r));
        return EXIT_FAILED;
    }
    sd_bus_set_method_call_timeout(*bus, (uint64_t)SEND_TIMEOUT * 1000);
    return EXIT_OK;
}

static int run_send(int argc, char **argv)
{
    const char *app = "notify", *icon = "", *summary = NULL, *body = "";
    int urgency = URGENCY_NORMAL;
    int32_t timeout = -1;
    uint32_t replaces = 0;
    int i = 2;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; ++i) {
        const char *option = argv[i];
        if (strcmp(option, "--") == 0) {
            ++i;
            break;
        }
        if (i + 1 >= argc || option[2]) {
            usage(stderr);
            return EXIT_USAGE;
        }
        const char *value = argv[++i];
        switch (option[1]) {
        case 'a':
            app = value;
            break;
        case 'i':
            icon = value;
            break;
        case 'u':
            urgency = strcmp(value, "low") == 0        ? URGENCY_LOW
                    : strcmp(value, "normal") == 0     ? URGENCY_NORMAL
                    : strcmp(value, "critical") == 0   ? URGENCY_CRITICAL
                                                       : -1;
            if (urgency < 0) {
                fprintf(stderr, "notify: urgency is low, normal or critical\n");
                return EXIT_USAGE;
            }
            break;
        case 't': {
            char *end;
            long v = strtol(value, &end, 10);
            if (end == value || *end || v < -1 || v > INT32_MAX) {
                fprintf(stderr, "notify: -t takes milliseconds (-1 for the default, 0 for never)\n");
                return EXIT_USAGE;
            }
            timeout = (int32_t)v;
            break;
        }
        case 'r':
            if (!parse_u32(value, &replaces)) {
                fprintf(stderr, "notify: -r takes a notification ID\n");
                return EXIT_USAGE;
            }
            break;
        default:
            usage(stderr);
            return EXIT_USAGE;
        }
    }
    if (i >= argc || argc - i > 2) {
        usage(stderr);
        return EXIT_USAGE;
    }
    summary = argv[i];
    if (i + 1 < argc)
        body = argv[i + 1];

    sd_bus *bus;
    if (client_bus(&bus))
        return EXIT_FAILED;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    int r = sd_bus_call_method(bus, NOTIFY_NAME, NOTIFY_PATH, NOTIFY_INTERFACE, "Notify", &error, &reply,
                               "susssasa{sv}i", app, replaces, icon, summary, body, 0, 1, "urgency", "y",
                               (uint8_t)urgency, timeout);
    uint32_t id = 0;
    if (r >= 0)
        r = sd_bus_message_read_basic(reply, 'u', &id);
    if (r < 0)
        fprintf(stderr, "notify: no notification server answered: %s\n",
                error.message ? error.message : strerror(-r));
    else
        printf("%u\n", id);
    sd_bus_error_free(&error);
    sd_bus_message_unref(reply);
    sd_bus_flush_close_unref(bus);
    return r < 0 ? EXIT_FAILED : EXIT_OK;
}

static int run_close(int argc, char **argv)
{
    uint32_t id;
    if (argc != 3 || !parse_u32(argv[2], &id)) {
        usage(stderr);
        return EXIT_USAGE;
    }
    sd_bus *bus;
    if (client_bus(&bus))
        return EXIT_FAILED;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method(bus, NOTIFY_NAME, NOTIFY_PATH, NOTIFY_INTERFACE, "CloseNotification", &error, NULL,
                               "u", id);
    if (r < 0)
        fprintf(stderr, "notify: no notification server answered: %s\n",
                error.message ? error.message : strerror(-r));
    sd_bus_error_free(&error);
    sd_bus_flush_close_unref(bus);
    return r < 0 ? EXIT_FAILED : EXIT_OK;
}

/* The icon name for an OSD of a kind at a level. */
static const char *osd_icon(const char *kind, int value, bool muted)
{
    if (strcmp(kind, "volume") == 0) {
        if (muted || value == 0)
            return "audio-volume-muted";
        return value < 34 ? "audio-volume-low" : value < 67 ? "audio-volume-medium" : "audio-volume-high";
    }
    if (strcmp(kind, "microphone") == 0)
        return muted ? "audio-input-microphone-muted" : "audio-input-microphone";
    if (strcmp(kind, "brightness") == 0)
        return "display-brightness";
    return kind;
}

/* notify osd: the level popup, sent without waiting for an answer, so a
   held key never waits on the bus. */
static int run_osd(int argc, char **argv)
{
    bool muted = argc == 5 && strcmp(argv[4], "--muted") == 0;
    uint32_t value;
    if ((argc != 4 && !muted) || !argv[2][0] || !parse_u32(argv[3], &value) || value > MAX_OSD_VALUE) {
        usage(stderr);
        return EXIT_USAGE;
    }
    const char *kind = argv[2];
    char summary[MAX_TAG];
    snprintf(summary, sizeof summary, "%s", kind);
    summary[0] = (char)toupper((unsigned char)summary[0]);

    sd_bus *bus;
    if (client_bus(&bus))
        return EXIT_FAILED;
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(bus, &m, NOTIFY_NAME, NOTIFY_PATH, NOTIFY_INTERFACE, "Notify");
    if (r >= 0)
        r = sd_bus_message_append(m, "susssasa{sv}i", "notify", 0, osd_icon(kind, (int)value, muted), summary, "", 0,
                                  4, "value", "i", (int32_t)value, "x-canonical-private-synchronous", "s", kind,
                                  "muted", "b", muted, "transient", "b", 1, -1);
    if (r >= 0)
        r = sd_bus_message_set_expect_reply(m, 0);
    if (r >= 0)
        r = sd_bus_send(bus, m, NULL);
    if (r >= 0)
        r = sd_bus_flush(bus);
    if (r < 0)
        fprintf(stderr, "notify: can't send the OSD: %s\n", strerror(-r));
    sd_bus_message_unref(m);
    sd_bus_flush_close_unref(bus);
    return r < 0 ? EXIT_FAILED : EXIT_OK;
}

/* notify dnd, history and clear: org.desk.Notify's methods, starting the
   daemon if needed. */
static int run_desk(int argc, char **argv)
{
    const char *method = NULL;
    int on = 0;
    bool query = false, print = false;
    if (strcmp(argv[1], "dnd") == 0) {
        print = true;
        if (argc == 2)
            query = true;
        else if (argc == 3 && strcmp(argv[2], "toggle") == 0)
            method = "ToggleDnd";
        else if (argc == 3 && (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0))
            method = "SetDnd", on = strcmp(argv[2], "on") == 0;
    } else if (argc == 2) {
        method = strcmp(argv[1], "history") == 0 ? "ToggleHistory" : "Clear";
    }
    if (!method && !query) {
        usage(stderr);
        return EXIT_USAGE;
    }
    sd_bus *bus;
    if (client_bus(&bus))
        return EXIT_FAILED;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    int dnd = 0, r;
    if (query)
        r = sd_bus_get_property_trivial(bus, NOTIFY_NAME, DESK_NOTIFY_PATH, DESK_NOTIFY_INTERFACE, "Dnd", &error,
                                        'b', &dnd);
    else if (strcmp(method, "SetDnd") == 0)
        r = sd_bus_call_method(bus, NOTIFY_NAME, DESK_NOTIFY_PATH, DESK_NOTIFY_INTERFACE, method, &error, &reply,
                               "b", on);
    else
        r = sd_bus_call_method(bus, NOTIFY_NAME, DESK_NOTIFY_PATH, DESK_NOTIFY_INTERFACE, method, &error, &reply,
                               "");
    if (r >= 0 && !query && print)
        r = sd_bus_message_read_basic(reply, 'b', &dnd);
    if (r < 0)
        fprintf(stderr, "notify: no notification server answered: %s\n",
                error.message ? error.message : strerror(-r));
    else if (print)
        puts(dnd ? "on" : "off");
    sd_bus_error_free(&error);
    sd_bus_message_unref(reply);
    sd_bus_flush_close_unref(bus);
    return r < 0 ? EXIT_FAILED : EXIT_OK;
}

int main(int argc, char **argv)
{
    if (argc == 1)
        return run_daemon();
    if (strcmp(argv[1], "send") == 0)
        return run_send(argc, argv);
    if (strcmp(argv[1], "close") == 0)
        return run_close(argc, argv);
    if (strcmp(argv[1], "osd") == 0)
        return run_osd(argc, argv);
    if (strcmp(argv[1], "dnd") == 0 || strcmp(argv[1], "history") == 0 || strcmp(argv[1], "clear") == 0)
        return run_desk(argc, argv);
    if (argc == 2 && (strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "--version") == 0)) {
        puts("notify " NOTIFY_VERSION);
        return EXIT_OK;
    }
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage(stdout);
        return EXIT_OK;
    }
    usage(stderr);
    return EXIT_USAGE;
}
