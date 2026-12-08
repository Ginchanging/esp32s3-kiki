/* dash_pix_commit_changed(): only the rectangle around changed pixels is redrawn,
 * and the screen then matches a full redraw byte for byte. */
#include "dash_pix.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint16_t framebuffer[240 * 320], reference[240 * 320];
static lv_area_t flushed;
static int flushes;

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *px)
{
    (void)px;
    if (!flushes++) {
        flushed = *area;
    } else { /* union */
        if (area->x1 < flushed.x1) flushed.x1 = area->x1;
        if (area->y1 < flushed.y1) flushed.y1 = area->y1;
        if (area->x2 > flushed.x2) flushed.x2 = area->x2;
        if (area->y2 > flushed.y2) flushed.y2 = area->y2;
    }
    lv_display_flush_ready(d);
}

static void refresh(void)
{
    flushes = 0;
    lv_refr_now(NULL);
}

static bool flushed_is(int x1, int y1, int x2, int y2)
{
    return flushes && flushed.x1 == x1 && flushed.y1 == y1 && flushed.x2 == x2 && flushed.y2 == y2;
}

/* The screen as it is must equal the screen redrawn from scratch. */
static void assert_same_as_full_redraw(void)
{
    memcpy(reference, framebuffer, sizeof(framebuffer));
    lv_obj_invalidate(lv_screen_active());
    refresh();
    assert(!memcmp(reference, framebuffer, sizeof(framebuffer)));
}

int main(void)
{
    lv_init();
    lv_display_t *d = lv_display_create(240, 320);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, framebuffer, NULL, sizeof(framebuffer), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x203040), 0);
    lv_obj_t *under = lv_label_create(scr); /* something behind the transparent pixels */
    lv_label_set_text(under, "Kiki under the canvas");
    lv_obj_set_pos(under, 30, 70);

    dash_pix_t p;
    assert(dash_pix_create(&p, scr, 64, 48));
    lv_obj_set_pos(p.img, 40, 50);
    dash_pix_rect(&p, 4, 4, 20, 20, dash_argb(0xFF8800));
    dash_pix_commit_changed(&p); /* first time: the whole image */
    refresh();
    assert(p.shadow && flushes);
    refresh();
    assert(!flushes);

    dash_pix_commit_changed(&p); /* nothing changed: nothing to redraw */
    refresh();
    assert(!flushes);

    dash_pix_rect(&p, 30, 10, 3, 2, dash_argb(0x000000)); /* a blink */
    dash_pix_commit_changed(&p);
    refresh();
    assert(flushed_is(70, 60, 72, 61));
    assert_same_as_full_redraw();

    /* Two separate changes, one of them semi-transparent: one bounding box. */
    dash_pix_rect(&p, 2, 40, 2, 2, 0x80FFFFFFu);
    dash_pix_rect(&p, 60, 3, 1, 1, dash_argb(0x00FF00));
    dash_pix_commit_changed(&p);
    refresh();
    assert(flushed_is(42, 53, 100, 91));
    assert_same_as_full_redraw();

    /* Clearing back to transparent, as compose() does before each frame. */
    dash_pix_clear(&p, 0);
    dash_pix_rect(&p, 4, 4, 20, 20, dash_argb(0xFF8800));
    dash_pix_commit_changed(&p);
    refresh();
    assert(flushed_is(42, 53, 100, 91));
    assert_same_as_full_redraw();

    /* Moved and redrawn in the same frame, as Kiki's bounce does. */
    lv_obj_set_pos(p.img, 120, 200);
    dash_pix_rect(&p, 10, 30, 5, 5, dash_argb(0x3355FF));
    dash_pix_commit_changed(&p);
    refresh();
    assert_same_as_full_redraw();

    dash_pix_destroy(&p);
    puts("dash_pix_commit_changed: changed rectangles only, same pixels as a full redraw");
    return 0;
}
