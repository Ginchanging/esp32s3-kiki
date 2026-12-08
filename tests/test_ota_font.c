/* dash_font_ota48 (scripts/subset_lv_font.py) renders every number the OTA screen
 * shows exactly like LVGL's full Montserrat 48, which only the simulator still builds. */
#include "lvgl.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(dash_font_ota48)

#if !LV_FONT_MONTSERRAT_48
#error "the simulator build keeps Montserrat 48 for this comparison"
#endif

static uint16_t framebuffer[240 * 80], reference[240 * 80];

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *px)
{
    (void)area;
    (void)px;
    lv_display_flush_ready(d);
}

/* Leaves the result in framebuffer. */
static void render(lv_obj_t *label, const lv_font_t *font, const char *text)
{
    lv_obj_set_style_text_font(label, font, 0);
    lv_label_set_text(label, text);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
}

int main(void)
{
    lv_init();
    lv_display_t *d = lv_display_create(240, 80);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, framebuffer, NULL, sizeof(framebuffer), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0x1b1d2a), 0);

    /* The same label as dash_ota_ui.c's number. */
    lv_obj_t *l = lv_label_create(lv_screen_active());
    lv_obj_set_pos(l, 10, 10);
    lv_obj_set_size(l, 216, 56);
    lv_obj_set_style_text_color(l, lv_color_hex(0xF2B45C), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);

    /* The comparison sees a one-digit difference. */
    render(l, &lv_font_montserrat_48, "41%");
    memcpy(reference, framebuffer, sizeof(framebuffer));
    render(l, &lv_font_montserrat_48, "42%");
    assert(memcmp(reference, framebuffer, sizeof(framebuffer)));

    char text[8];
    int checked = 0;
    for (int i = 0; i <= 110; ++i) {
        if (i <= 100) snprintf(text, sizeof(text), "%d%%", i); /* download progress */
        else snprintf(text, sizeof(text), "%d", i - 101);     /* countdown digits */
        render(l, &lv_font_montserrat_48, text);
        memcpy(reference, framebuffer, sizeof(framebuffer));
        render(l, &dash_font_ota48, text);
        if (memcmp(reference, framebuffer, sizeof(framebuffer))) {
            fprintf(stderr, "\"%s\" differs\n", text);
            return 1;
        }
        ++checked;
    }
    printf("dash_font_ota48 matches Montserrat 48 on %d strings\n", checked);
    return 0;
}
