#include "dash_pix.h"

#include <string.h>

#include "dash_ui.h"
#include "sprites/dash_sprites.h"

static void *(*pixel_alloc)(size_t);
static void (*pixel_free)(void *);

void dash_ui_set_pixel_alloc(void *(*alloc)(size_t bytes), void (*release)(void *ptr))
{
    bool both = alloc && release;
    pixel_alloc = both ? alloc : NULL;
    pixel_free = both ? release : NULL;
}

void *dash_pix_alloc(size_t bytes)
{
    return pixel_alloc ? pixel_alloc(bytes) : lv_malloc(bytes);
}

void dash_pix_free(void *ptr)
{
    if (!ptr) return;
    if (pixel_free) pixel_free(ptr);
    else lv_free(ptr);
}

bool dash_pix_create(dash_pix_t *p, lv_obj_t *parent, int w, int h)
{
    memset(p, 0, sizeof(*p));
    size_t bytes = (size_t)w * h * 4;
    p->px = dash_pix_alloc(bytes);
    if (!p->px) {
        return false;
    }
    p->w = w;
    p->h = h;
    memset(p->px, 0, (size_t)w * h * 4);
    p->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    p->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    p->dsc.header.w = (uint32_t)w;
    p->dsc.header.h = (uint32_t)h;
    p->dsc.header.stride = (uint32_t)w * 4;
    p->dsc.data_size = (uint32_t)w * h * 4;
    p->dsc.data = (const uint8_t *)p->px;
    p->img = lv_image_create(parent);
    lv_image_set_src(p->img, &p->dsc);
    return true;
}

void dash_pix_destroy(dash_pix_t *p)
{
    dash_pix_free(p->px);
    dash_pix_free(p->shadow);
    memset(p, 0, sizeof(*p));
}

void dash_pix_clear(dash_pix_t *p, uint32_t argb)
{
    for (int i = 0; i < p->w * p->h; ++i) {
        p->px[i] = argb;
    }
}

void dash_pix_commit(dash_pix_t *p)
{
    /* LV_CACHE_DEF_SIZE is 0: no decoded-image cache to drop, a redraw is enough */
    lv_obj_invalidate(p->img);
}

void dash_pix_commit_changed(dash_pix_t *p)
{
    const int w = p->w;
    if (!p->shadow) {
        p->shadow = dash_pix_alloc((size_t)w * p->h * 4);
        if (p->shadow) memcpy(p->shadow, p->px, (size_t)w * p->h * 4);
        lv_obj_invalidate(p->img);
        return;
    }
    int x0 = w, y0 = -1, x1 = -1, y1 = -1;
    for (int y = 0; y < p->h; ++y) {
        const uint32_t *now = p->px + (size_t)y * w;
        uint32_t *was = p->shadow + (size_t)y * w;
        if (!memcmp(now, was, (size_t)w * 4)) continue;
        int l = 0, r = w - 1;
        while (now[l] == was[l]) ++l;
        while (now[r] == was[r]) --r;
        memcpy(was + l, now + l, (size_t)(r - l + 1) * 4);
        if (l < x0) x0 = l;
        if (r > x1) x1 = r;
        if (y0 < 0) y0 = y;
        y1 = y;
    }
    if (y0 < 0) return; /* nothing changed */
    lv_area_t area;
    lv_obj_get_coords(p->img, &area); /* the image is shown 1:1 */
    area.x2 = area.x1 + x1;
    area.y2 = area.y1 + y1;
    area.x1 += x0;
    area.y1 += y0;
    lv_obj_invalidate_area(p->img, &area);
}

void dash_pix_rect(dash_pix_t *p, int x, int y, int w, int h, uint32_t argb)
{
    for (int yy = y < 0 ? 0 : y; yy < y + h && yy < p->h; ++yy) {
        for (int xx = x < 0 ? 0 : x; xx < x + w && xx < p->w; ++xx) {
            p->px[yy * p->w + xx] = argb;
        }
    }
}

void dash_pix_sprite(dash_pix_t *p, const uint8_t *spr, int sw, int sh, int x, int y, int scale)
{
    for (int sy = 0; sy < sh; ++sy) {
        for (int sx = 0; sx < sw; ++sx) {
            int i = sy * sw + sx;
            uint8_t idx = (i & 1) ? (spr[i >> 1] & 0x0F) : (spr[i >> 1] >> 4);
            if (idx) {
                dash_pix_rect(p, x + sx * scale, y + sy * scale, scale, scale, dash_sprite_palette[idx]);
            }
        }
    }
}

/* 5x7 glyphs, one byte per row, bit 4 = leftmost column */
static const uint8_t *glyph(char c)
{
    static const uint8_t digits[10][7] = {
        {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
        {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},
        {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
        {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
        {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
    };
    static const uint8_t colon[7] = {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00};
    static const uint8_t dash[7] = {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00};
    static const uint8_t pct[7] = {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03};
    static const uint8_t slash[7] = {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10};
    static const uint8_t letters[26][7] = {
        {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},
        {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C},
        {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},
        {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
        {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C},
        {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},
        {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11},
        {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},
        {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},
        {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},
        {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},
        {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}, {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},
        {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},
    };
    static const uint8_t bang[7] = {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04};
    static const uint8_t plus[7] = {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00};
    static const uint8_t times[7] = {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}; /* 'x' */
    static const uint8_t dot[7] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18};   /* '.' */
    static const uint8_t blank[7] = {0};
    if (c >= '0' && c <= '9') {
        return digits[c - '0'];
    }
    if (c >= 'A' && c <= 'Z') {
        return letters[c - 'A'];
    }
    switch (c) {
    case 'x':
        return times;
    case '.':
        return dot;
    case '!':
        return bang;
    case '+':
        return plus;
    case ':':
        return colon;
    case '-':
        return dash;
    case '%':
        return pct;
    case '/':
        return slash;
    default:
        return blank;
    }
}

static int glyph_w(char c)
{
    return c == '.' ? 2 : c == ':' ? 4 : c == ' ' ? 3 : 5;
}

int dash_pix_text_width(const char *s, int scale)
{
    int w = 0;
    for (; *s; ++s) {
        w += (glyph_w(*s) + 1) * scale;
    }
    return w ? w - scale : 0;
}

int dash_pix_text(dash_pix_t *p, const char *s, int x, int y, int scale, uint32_t argb)
{
    int x0 = x;
    for (; *s; ++s) {
        const uint8_t *g = glyph(*s);
        int gw = glyph_w(*s);
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (g[row] & (0x10 >> col)) {
                    dash_pix_rect(p, x + col * scale, y + row * scale, scale, scale, argb);
                }
            }
        }
        x += (gw + 1) * scale;
    }
    return x - x0;
}

static bool cell_set(const char *rows, int stride, int w, int h, int cx, int cy, const uint32_t palette[128])
{
    if (cx < 0 || cy < 0 || cx >= w || cy >= h) return false;
    unsigned char c = (unsigned char)rows[cy * stride + cx];
    return c < 128 && palette[c];
}

void dash_pix_chars(dash_pix_t *p, const char *rows, int stride, int w, int h, int x, int y, int scale,
                    const uint32_t palette[128], uint32_t outline)
{
    for (int cy = -1; cy <= h; ++cy) {
        for (int cx = -1; cx <= w; ++cx) {
            if (cell_set(rows, stride, w, h, cx, cy, palette)) {
                unsigned char c = (unsigned char)rows[cy * stride + cx];
                dash_pix_rect(p, x + cx * scale, y + cy * scale, scale, scale, dash_argb(palette[c]));
            } else if (outline && (cell_set(rows, stride, w, h, cx - 1, cy, palette) ||
                                   cell_set(rows, stride, w, h, cx + 1, cy, palette) ||
                                   cell_set(rows, stride, w, h, cx, cy - 1, palette) ||
                                   cell_set(rows, stride, w, h, cx, cy + 1, palette))) {
                dash_pix_rect(p, x + cx * scale, y + cy * scale, scale, scale, outline);
            }
        }
    }
}

static uint32_t utf8_next(const char **sp)
{
    const unsigned char *s = (const unsigned char *)*sp;
    if (!*s) return 0;
    uint32_t cp;
    if (s[0] < 0x80) {
        cp = s[0];
        *sp += 1;
    } else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
        *sp += 2;
    } else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *sp += 3;
    } else if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
             ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        *sp += 4;
    } else {
        cp = s[0];
        *sp += 1;
    }
    return cp;
}

static uint32_t utf8_peek(const char *s)
{
    return utf8_next(&s);
}

int dash_pix_font_width(const lv_font_t *font, const char *utf8)
{
    if (!font || !utf8) return 0;
    int w = 0;
    const char *s = utf8;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        uint32_t next = *s ? utf8_peek(s) : 0;
        w += (int)lv_font_get_glyph_width(font, cp, next);
    }
    return w;
}

static void blend_over(uint32_t *dst, uint32_t rgb, uint32_t a)
{
    if (a == 0) return;
    if (a >= 255) {
        *dst = 0xFF000000u | (rgb & 0xFFFFFFu);
        return;
    }
    uint32_t bg = *dst;
    uint32_t bga = (bg >> 24) & 0xFFu;
    if (bga == 0) {
        *dst = (a << 24) | (rgb & 0xFFFFFFu);
        return;
    }
    uint32_t fr = (rgb >> 16) & 0xFFu, fg = (rgb >> 8) & 0xFFu, fb = rgb & 0xFFu;
    uint32_t br = (bg >> 16) & 0xFFu, bgc = (bg >> 8) & 0xFFu, bb = bg & 0xFFu;
    uint32_t inv = 255u - a;
    uint32_t r = (fr * a + br * inv + 127u) / 255u;
    uint32_t g = (fg * a + bgc * inv + 127u) / 255u;
    uint32_t b = (fb * a + bb * inv + 127u) / 255u;
    uint32_t out_a = a + (bga * inv + 127u) / 255u;
    *dst = (out_a << 24) | (r << 16) | (g << 8) | b;
}

void dash_pix_font_text(dash_pix_t *p, const lv_font_t *font, const char *utf8,
                        int x, int y, uint32_t rgb, uint8_t opa)
{
    if (!p || !p->px || !font || !utf8 || opa == 0) return;
    int baseline_y = y + font->line_height - font->base_line;
    const char *s = utf8;
    int pen_x = x;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        uint32_t next = *s ? utf8_peek(s) : 0;
        lv_font_glyph_dsc_t g;
        memset(&g, 0, sizeof(g));
        if (!lv_font_get_glyph_dsc(font, &g, cp, next)) continue;
        if (g.box_w > 0 && g.box_h > 0) {
            lv_draw_buf_t *tmp = lv_draw_buf_create(g.box_w, g.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
            if (tmp) {
                const lv_draw_buf_t *bm = (const lv_draw_buf_t *)lv_font_get_glyph_bitmap(&g, tmp);
                if (bm && bm->data) {
                    int gx0 = pen_x + g.ofs_x;
                    int gy0 = baseline_y - g.box_h - g.ofs_y;
                    uint32_t stride = bm->header.stride;
                    for (int row = 0; row < g.box_h; ++row) {
                        int py = gy0 + row;
                        if (py < 0 || py >= p->h) continue;
                        const uint8_t *src = bm->data + (size_t)row * stride;
                        uint32_t *dst = p->px + (size_t)py * (size_t)p->w;
                        for (int col = 0; col < g.box_w; ++col) {
                            int px = gx0 + col;
                            if (px < 0 || px >= p->w) continue;
                            uint8_t m = src[col];
                            if (!m) continue;
                            uint32_t a = opa == 255 ? (uint32_t)m : (((uint32_t)m * opa + 127u) / 255u);
                            blend_over(&dst[px], rgb, a);
                        }
                    }
                }
                lv_font_glyph_release_draw_data(&g);
                lv_draw_buf_destroy(tmp);
            }
        }
        pen_x += g.adv_w;
    }
}
