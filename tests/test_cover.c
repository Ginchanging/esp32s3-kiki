/* Album covers: id format, the darkened backdrop, thumbnails and the labelled demo. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dash_cover.h"

static uint32_t luma(uint32_t rgb)
{
    return (2126 * ((rgb >> 16) & 255) + 7152 * ((rgb >> 8) & 255) + 722 * (rgb & 255)) / 10000;
}

int main(void)
{
    assert(dash_cover_id_valid("0123456789abcdef", 16));
    assert(!dash_cover_id_valid("0123456789abcdeg", 16));
    assert(!dash_cover_id_valid("0123456789ABCDEF", 16));
    assert(!dash_cover_id_valid("0123", 4));
    assert(!dash_cover_id_valid(NULL, 16));

    uint16_t *px = malloc(DASH_COVER_BYTES);
    assert(px);
    /* White cover: the backdrop is darkened grey, top brighter than bottom, white text readable. */
    for (int i = 0; i < DASH_COVER_W * DASH_COVER_H; ++i) px[i] = 0xFFFF;
    uint32_t top, bottom;
    dash_cover_tint(px, &top, &bottom);
    assert(luma(top) <= 90 && luma(bottom) <= 56 && luma(top) > luma(bottom) && luma(bottom) > 40);
    assert(((top >> 16) & 255) == (top & 255)); /* hue kept: still grey */
    /* A dark cover keeps its colour. */
    for (int i = 0; i < DASH_COVER_W * DASH_COVER_H; ++i) px[i] = (uint16_t)(4 << 11); /* dark red */
    dash_cover_tint(px, &top, &bottom);
    assert(top == bottom && top == 0x210000);

    /* Top half red, bottom half blue: the thumbnail averages across the seam. */
    for (int y = 0; y < DASH_COVER_H; ++y) {
        for (int x = 0; x < DASH_COVER_W; ++x) px[y * DASH_COVER_W + x] = y < 100 ? 0xF800 : 0x001F;
    }
    uint32_t thumb[84 * 84];
    dash_cover_scale(px, thumb, 84);
    assert(thumb[0] == 0xFFFF0000u && thumb[84 * 84 - 1] == 0xFF0000FFu);
    uint32_t seam = thumb[41 * 84 + 10]; /* source rows 97..99 red; row 42 covers 100..102 */
    assert(seam == 0xFFFF0000u);
    seam = thumb[42 * 84 + 10];
    assert(seam == 0xFF0000FFu);
    uint32_t odd[3 * 3];
    dash_cover_scale(px, odd, 3); /* 66.7 rows per cell: the middle cell mixes both */
    assert(((odd[4] >> 16) & 255) > 0 && (odd[4] & 255) > 0 && (odd[4] >> 24) == 255);

    dash_cover_demo(px);
    dash_cover_tint(px, &top, &bottom);
    assert(top != bottom);
    assert(px[(DASH_COVER_H - 16 - 35) * DASH_COVER_W + 16] == 0xFFFF); /* the "D" of DEMO */
    free(px);
    puts("cover ok");
    return 0;
}
