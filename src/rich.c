#define _GNU_SOURCE
#include "callia.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "desk.h"

/* Text over more than one line: wrapped at a width, cut at a number of
   lines with "…", and with markup (<b>, <i>, <u>, <a href>, <br> and
   entities, as notifications send it). A layout is lines of runs, each run
   one style; layouts are kept, as a text is measured, drawn and hit many
   times for each change. */

enum { STYLE_BOLD = 1, STYLE_ITALIC = 2, STYLE_UNDERLINE = 4 };

struct span {
    size_t start, end;
    unsigned style;
    int link; /* Index into links, or -1. */
};

struct parsed {
    char *text;
    size_t length, capacity;
    struct span *spans; /* Cover the text from 0 to length, in order. */
    size_t count, span_capacity;
    char **links;
    size_t link_count;
};

static bool append(struct parsed *p, const char *text, size_t length, unsigned style, int link)
{
    if (p->length + length + 1 > p->capacity) {
        size_t capacity = p->capacity ? p->capacity : 64;
        while (capacity < p->length + length + 1)
            capacity *= 2;
        char *grown = realloc(p->text, capacity);
        if (!grown)
            return false;
        p->text = grown;
        p->capacity = capacity;
    }
    struct span *last = p->count ? &p->spans[p->count - 1] : NULL;
    if (!last || last->style != style || last->link != link) {
        if (p->count == p->span_capacity) {
            size_t capacity = p->span_capacity ? p->span_capacity * 2 : 8;
            struct span *grown = realloc(p->spans, capacity * sizeof *grown);
            if (!grown)
                return false;
            p->spans = grown;
            p->span_capacity = capacity;
        }
        p->spans[p->count++] = (struct span){p->length, p->length, style, link};
        last = &p->spans[p->count - 1];
    }
    memcpy(p->text + p->length, text, length);
    p->length += length;
    p->text[p->length] = '\0';
    last->end = p->length;
    return true;
}

static void parsed_free(struct parsed *p)
{
    free(p->text);
    free(p->spans);
    for (size_t i = 0; i < p->link_count; ++i)
        free(p->links[i]);
    free(p->links);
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

/* Only these are links: a file: link could start a program. */
static bool link_allowed(const char *url)
{
    return strncasecmp(url, "http://", 7) == 0 || strncasecmp(url, "https://", 8) == 0 ||
           strncasecmp(url, "mailto:", 7) == 0;
}

/* Other tags are dropped with their text kept; a '<' or '&' that doesn't
   start a tag or an entity is text. */
static bool parse_markup(struct parsed *out, const char *text)
{
    int bold = 0, italic = 0, underline = 0, link = -1;
    size_t i = 0, plain = 0;
#define STYLE() ((bold ? STYLE_BOLD : 0) | (italic ? STYLE_ITALIC : 0) | (underline ? STYLE_UNDERLINE : 0))
#define FLUSH()                                                                                                   \
    do {                                                                                                          \
        if (i > plain && !append(out, text + plain, i - plain, STYLE(), link))                                    \
            return false;                                                                                         \
    } while (0)
    while (text[i]) {
        if (text[i] == '&') {
            char buffer[4];
            size_t produced, taken = entity(text + i, buffer, &produced);
            if (taken) {
                FLUSH();
                if (!append(out, buffer, produced, STYLE(), link))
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
            if (!append(out, "\n", 1, STYLE(), link))
                return false;
        } else if (IS("a")) {
            link = -1;
            if (!closing) {
                char *href = tag_href(text + p, end - p);
                char **links = href && link_allowed(href) ? reallocarray(out->links, out->link_count + 1, sizeof *links)
                                                          : NULL;
                if (links) {
                    out->links = links;
                    link = (int)out->link_count;
                    out->links[out->link_count++] = href;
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

/* Layout */

/* One line: bytes [start, end) of the parsed text. */
struct line {
    size_t start, end;
    bool ellipsis;
};

static const struct span *span_at(const struct parsed *p, size_t offset, size_t *index)
{
    while (*index + 1 < p->count && p->spans[*index].end <= offset)
        ++*index;
    return p->count ? &p->spans[*index] : NULL;
}

static DeskFont *style_font(DeskFont *const fonts[4], unsigned style)
{
    return fonts[style & (STYLE_BOLD | STYLE_ITALIC)];
}

/* Break one line starting at start within limit pixels: at the last space
   that fits, else at the last character that fits (at least one). *next is
   where the following line starts. */
static struct line break_line(DeskFont *const fonts[4], const struct parsed *p, size_t start, long limit, size_t *next)
{
    size_t index = 0, space = SIZE_MAX;
    long x = 0;
    const char *end = p->text + p->length;
    for (size_t i = start; i < p->length;) {
        const char *c = p->text + i;
        uint32_t code = desk_utf8_next(&c, end);
        size_t after = (size_t)(c - p->text);
        if (code == '\n') {
            *next = after;
            return (struct line){start, i, false};
        }
        const struct span *s = span_at(p, i, &index);
        long width = desk_char_width(style_font(fonts, s ? s->style : 0), code);
        if (x + width > limit && i > start) {
            if (space != SIZE_MAX && space > start) {
                size_t resume = space + 1;
                while (resume < p->length && p->text[resume] == ' ')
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
    *next = p->length;
    return (struct line){start, p->length, false};
}

static const char ellipsis[] = "…";

struct entry {
    char *font, *text;
    float size, width;
    double scale;
    bool markup;
    int max_lines;
    double used;
    RichLayout layout;
    char *fonts[4]; /* The runs' patterns point here. */
};

enum { CACHE = 64 };

static struct entry cache[CACHE];
static size_t cache_count;

static void entry_free(struct entry *e)
{
    for (int l = 0; l < e->layout.line_count; ++l) {
        RichLine *line = &e->layout.lines[l];
        for (int r = 0; r < line->run_count; ++r)
            free((char *)line->runs[r].text);
        free(line->runs);
    }
    free(e->layout.lines);
    for (int i = 0; i < e->layout.link_count; ++i)
        free(e->layout.links[i]);
    free(e->layout.links);
    for (int i = 0; i < 4; ++i)
        free(e->fonts[i]);
    free(e->font);
    free(e->text);
    *e = (struct entry){0};
}

static bool add_run(RichLine *line, const char *text, size_t length, const char *font, float x, float width,
                    unsigned style, int link)
{
    RichRun *grown = realloc(line->runs, (size_t)(line->run_count + 1) * sizeof *grown);
    if (!grown)
        return false;
    line->runs = grown;
    char *copy = strndup(text, length);
    if (!copy)
        return false;
    line->runs[line->run_count++] = (RichRun){copy, font, x, width, link, (style & STYLE_UNDERLINE) != 0};
    return true;
}

/* Lay the parsed text out into e->layout at e's size, scale and width. */
static bool lay_out(struct entry *e, struct parsed *p)
{
    static const char *const suffixes[4] = {"", ":bold", ":italic", ":bold:italic"};
    DeskFont *fonts[4];
    double pixel = round(e->size * e->scale * 64) / 64;
    for (int i = 0; i < 4; ++i) {
        size_t length = strlen(e->font) + strlen(suffixes[i]) + 1;
        if (!(e->fonts[i] = malloc(length)))
            return false;
        snprintf(e->fonts[i], length, "%s%s", e->font, suffixes[i]);
        fonts[i] = render_font(e->fonts[i], pixel);
        if (!fonts[i])
            fonts[i] = i ? fonts[0] : NULL;
        if (!fonts[i])
            return false;
    }
    DeskFontMetrics metrics = desk_font_metrics(fonts[0]);
    RichLayout *layout = &e->layout;
    layout->line_height = (float)(metrics.height / e->scale);
    layout->ascent = (float)(metrics.ascent / e->scale);
    long limit = e->width >= 0 ? lround(e->width * e->scale) : LONG_MAX;
    int max = e->max_lines > 0 ? e->max_lines : INT_MAX;

    size_t pos = 0;
    int capacity = 0;
    bool first = true;
    while ((pos < p->length || first) && layout->line_count < max) {
        first = false;
        size_t next;
        struct line line = break_line(fonts, p, pos, limit, &next);
        if (layout->line_count == max - 1 && next < p->length) {
            long room = limit - desk_text_width(fonts[0], ellipsis, sizeof ellipsis - 1);
            line = break_line(fonts, p, pos, room > 0 ? room : 1, &next);
            while (line.end > line.start && p->text[line.end - 1] == ' ')
                --line.end;
            line.ellipsis = true;
        }
        if (layout->line_count == capacity) {
            capacity = capacity ? capacity * 2 : 4;
            RichLine *grown = realloc(layout->lines, (size_t)capacity * sizeof *grown);
            if (!grown)
                return false;
            layout->lines = grown;
        }
        RichLine *out = &layout->lines[layout->line_count++];
        *out = (RichLine){0};
        /* Runs: the line cut where the style or link changes. */
        size_t index = 0;
        long x = 0;
        unsigned last_style = 0;
        for (size_t i = line.start; i < line.end;) {
            const struct span *s = span_at(p, i, &index);
            size_t stop = s && s->end < line.end ? s->end : line.end;
            if (stop <= i)
                stop = line.end;
            unsigned style = s ? s->style : 0;
            int link = s ? s->link : -1;
            long width = desk_text_width(style_font(fonts, style), p->text + i, stop - i);
            if (!add_run(out, p->text + i, stop - i, e->fonts[style & 3], (float)(x / e->scale),
                         (float)(width / e->scale), style, link))
                return false;
            x += width;
            last_style = style;
            i = stop;
        }
        if (line.ellipsis) {
            long width = desk_text_width(style_font(fonts, last_style), ellipsis, sizeof ellipsis - 1);
            if (!add_run(out, ellipsis, sizeof ellipsis - 1, e->fonts[last_style & 3], (float)(x / e->scale),
                         (float)(width / e->scale), last_style & ~STYLE_UNDERLINE, -1))
                return false;
            x += width;
        }
        out->width = (float)(x / e->scale);
        if (out->width > layout->width)
            layout->width = out->width;
        pos = next;
    }
    layout->height = layout->line_height * (float)(layout->line_count ? layout->line_count : 1);
    layout->links = p->links;
    layout->link_count = (int)p->link_count;
    p->links = NULL;
    p->link_count = 0;
    return true;
}

const RichLayout *rich_layout(const char *font, float size, double scale, const char *text, bool markup, float width,
                              int max_lines)
{
    if (!font || !text)
        return NULL;
    struct entry *oldest = NULL;
    for (size_t i = 0; i < cache_count; ++i) {
        struct entry *e = &cache[i];
        if (e->size == size && e->scale == scale && e->width == width && e->markup == markup &&
            e->max_lines == max_lines && strcmp(e->text, text) == 0 && strcmp(e->font, font) == 0) {
            e->used = now_seconds();
            return &e->layout;
        }
        if (!oldest || e->used < oldest->used)
            oldest = e;
    }
    struct entry *e = cache_count < CACHE ? &cache[cache_count++] : oldest;
    if (e == oldest)
        entry_free(e);
    *e = (struct entry){.font = strdup(font), .text = strdup(text), .size = size, .width = width, .scale = scale,
                        .markup = markup, .max_lines = max_lines, .used = now_seconds()};
    struct parsed parsed = {0};
    bool ok = e->font && e->text;
    if (ok && markup)
        ok = parse_markup(&parsed, text);
    else if (ok)
        ok = append(&parsed, text, strlen(text), 0, -1);
    if (ok && !parsed.text)
        ok = append(&parsed, "", 0, 0, -1);
    ok = ok && lay_out(e, &parsed);
    parsed_free(&parsed);
    if (!ok) {
        entry_free(e);
        /* Keep the slot: an empty entry never matches. */
        e->font = strdup("");
        e->text = strdup("");
        e->size = -1;
        return NULL;
    }
    return &e->layout;
}

const char *rich_link_at(const RichLayout *layout, float x, float y)
{
    if (!layout || layout->line_height <= 0 || y < 0)
        return NULL;
    int l = (int)(y / layout->line_height);
    if (l >= layout->line_count)
        return NULL;
    const RichLine *line = &layout->lines[l];
    for (int r = 0; r < line->run_count; ++r) {
        const RichRun *run = &line->runs[r];
        if (run->link >= 0 && x >= run->x && x < run->x + run->width)
            return layout->links[run->link];
    }
    return NULL;
}

/* Layouts not used for a minute go, as textures do. */
void rich_trim(double now)
{
    for (size_t i = 0; i < cache_count;) {
        if (now - cache[i].used > 60) {
            entry_free(&cache[i]);
            cache[i] = cache[--cache_count];
        } else {
            ++i;
        }
    }
}

void rich_clear(void)
{
    for (size_t i = 0; i < cache_count; ++i)
        entry_free(&cache[i]);
    cache_count = 0;
}

const RichLayout *node_rich(const Node *node, double scale)
{
    if (node->kind != NODE_TEXT || !node->text ||
        !(node->markup || node->wrap || node->max_lines > 0 || strchr(node->text, '\n')))
        return NULL;
    float width = -1;
    if (node->wrap) {
        width = node->width >= 0 ? node->width : node->max_width;
        if (node->width < 0 && node->fit_w >= 0 && (width < 0 || node->fit_w < width))
            width = node->fit_w; /* Narrowed by its row: see tree_layout. */
    }
    if (width >= 0)
        width = fmaxf(0, width - node->padding[1] - node->padding[3]);
    return rich_layout(node->font, node->size, scale, node->text, node->markup, width, node->max_lines);
}
