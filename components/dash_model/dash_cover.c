#include "dash_cover.h"

#define TOP_MAX_Y 90    /* luminance caps (0..255) for the backdrop behind white text */
#define BOTTOM_MAX_Y 56

bool dash_cover_id_valid(const char *s, size_t len)
{
    if (!s || len != DASH_COVER_ID_LEN) return false;
    for (size_t i = 0; i < len; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

static void expand(uint16_t v, uint32_t *r, uint32_t *g, uint32_t *b)
{
    uint32_t r5 = (v >> 11) & 31, g6 = (v >> 5) & 63, b5 = v & 31;
    *r = (r5 << 3) | (r5 >> 2);
    *g = (g6 << 2) | (g6 >> 4);
    *b = (b5 << 3) | (b5 >> 2);
}

static uint32_t average(const uint16_t *px, int y0, int y1, uint32_t max_y)
{
    uint64_t sr = 0, sg = 0, sb = 0;
    uint32_t n = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = 0; x < DASH_COVER_W; ++x) {
            uint32_t r, g, b;
            expand(px[y * DASH_COVER_W + x], &r, &g, &b);
            sr += r, sg += g, sb += b, ++n;
        }
    }
    uint32_t r = (uint32_t)(sr / n), g = (uint32_t)(sg / n), b = (uint32_t)(sb / n);
    uint32_t y = (2126 * r + 7152 * g + 722 * b) / 10000;
    if (y > max_y) { /* keep the hue, lower the brightness */
        r = r * max_y / y;
        g = g * max_y / y;
        b = b * max_y / y;
    }
    return (r << 16) | (g << 8) | b;
}

void dash_cover_tint(const uint16_t *px, uint32_t *top_rgb, uint32_t *bottom_rgb)
{
    *top_rgb = average(px, 0, DASH_COVER_H / 3, TOP_MAX_Y);
    *bottom_rgb = average(px, DASH_COVER_H - DASH_COVER_H / 3, DASH_COVER_H, BOTTOM_MAX_Y);
}

void dash_cover_scale(const uint16_t *px, uint32_t *argb, int size)
{
    for (int dy = 0; dy < size; ++dy) {
        int y0 = dy * DASH_COVER_H / size, y1 = (dy + 1) * DASH_COVER_H / size;
        if (y1 <= y0) y1 = y0 + 1;
        for (int dx = 0; dx < size; ++dx) {
            int x0 = dx * DASH_COVER_W / size, x1 = (dx + 1) * DASH_COVER_W / size;
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t sr = 0, sg = 0, sb = 0, n = 0;
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    uint32_t r, g, b;
                    expand(px[y * DASH_COVER_W + x], &r, &g, &b);
                    sr += r, sg += g, sb += b, ++n;
                }
            }
            argb[dy * size + dx] = 0xFF000000u | ((sr / n) << 16) | ((sg / n) << 8) | (sb / n);
        }
    }
}

static uint16_t pack(uint32_t r, uint32_t g, uint32_t b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static uint32_t mix(uint32_t a, uint32_t b, int t, int n)
{
    return (a * (uint32_t)(n - t) + b * (uint32_t)t) / (uint32_t)n;
}

void dash_cover_demo(uint16_t *px)
{
    /* 5x7 glyphs D E M O, bit 4 = leftmost column */
    static const uint8_t font[4][7] = {
        {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C},
        {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},
        {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},
        {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
    };
    const int n = DASH_COVER_W + DASH_COVER_H;
    for (int y = 0; y < DASH_COVER_H; ++y) {
        for (int x = 0; x < DASH_COVER_W; ++x) {
            int t = x + y; /* violet at the top left, peach at the bottom right */
            uint32_t r = mix(0x7A, 0xFF, t, n), g = mix(0x5C, 0xB8, t, n), b = mix(0xE8, 0x9A, t, n);
            int dx = x - 128, dy = y - 78, d2 = dx * dx + dy * dy;
            if (d2 < 46 * 46) { /* a pale moon */
                r = 0xFF, g = 0xF1, b = 0xD6;
                if ((dx + 18) * (dx + 18) + (dy - 10) * (dy - 10) < 9 * 9) r = 0xF2, g = 0xDE, b = 0xC0;
            } else if (y > 132 && ((y - 132) / 6) % 2 == 0) { /* horizon stripes */
                r = r * 3 / 4, g = g * 3 / 4, b = b * 3 / 4;
            }
            px[y * DASH_COVER_W + x] = pack(r, g, b);
        }
    }
    const int scale = 5, x0 = 16, y0 = DASH_COVER_H - 16 - 7 * scale;
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (!(font[c][row] & (0x10 >> col))) continue;
                for (int yy = 0; yy < scale; ++yy) {
                    for (int xx = 0; xx < scale; ++xx) {
                        int x = x0 + (c * 6 + col) * scale + xx, y = y0 + row * scale + yy;
                        px[y * DASH_COVER_W + x] = pack(0xFF, 0xFF, 0xFF);
                    }
                }
            }
        }
    }
}
