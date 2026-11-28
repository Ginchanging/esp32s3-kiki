#include "dash_music_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_theme.h"
#include "dash_tools_ui.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh16)
LV_FONT_DECLARE(dash_font_zh20)

#define STAGE_W 220
#define STAGE_H 100
#define CELL 2 /* the stage is drawn in 2x2 "pixels" */
#define BARS 8
#define BAR_W 200
#define FRAME_MS 120

static struct {
    lv_obj_t *title, *artist, *badge, *time, *bar, *fill, *hint;
    dash_pix_t stage;
    lv_timer_t *timer;
    uint32_t frame;
    bool playing, drawn;
    int fill_w;
} mu;

static lv_obj_t *rect(lv_obj_t *p, int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *p, int x, int y, int w, int lines, const lv_font_t *font, uint32_t ink,
                      lv_text_align_t align)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lines * lv_font_get_line_height(font));
    lv_label_set_long_mode(l, lines > 1 ? LV_LABEL_LONG_MODE_WRAP : LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(ink), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_text(l, "");
    return l;
}

static void set_value(lv_obj_t *l, const char *s)
{
    if (l && strcmp(lv_label_get_text(l), s)) lv_label_set_text(l, s);
}

static void show(lv_obj_t *o, bool visible)
{
    if (o && lv_obj_is_hidden(o) == visible) lv_obj_set_hidden(o, !visible);
}

static void cell(int cx, int cy, uint32_t rgb)
{
    dash_pix_rect(&mu.stage, cx * CELL, cy * CELL, CELL, CELL, dash_argb(rgb));
}

/* A record turning under its arm, and a little spectrum beside it. */
static void draw_stage(void)
{
    if (!mu.stage.px) return;
    dash_pix_clear(&mu.stage, dash_argb(T_CARD));
    const int ox = 27, oy = 25, r = 22; /* disc centre/radius in cells */
    const float spin = (float)(mu.frame % 12) * (6.2831853f / 12.0f);
    for (int y = -r; y <= r; ++y) {
        for (int x = -r; x <= r; ++x) {
            int d2 = x * x + y * y;
            if (d2 > r * r) continue;
            uint32_t c = 0x1F1C27;
            if (d2 <= 3 * 3) c = d2 <= 1 ? T_CARD : 0xFF6B6B;           /* label and hole */
            else if (d2 <= 6 * 6) c = d2 <= 5 * 5 ? 0xFF8A75 : 0x1F1C27;
            else if ((int)sqrtf((float)d2) % 3 == 0) c = 0x2B2734;        /* grooves */
            if (d2 > 6 * 6) {
                float a = atan2f((float)y, (float)x) - spin;
                while (a < 0) a += 6.2831853f;
                if (a < 0.30f && c != 0x1F1C27) c = 0x5A5470;           /* light on the grooves */
            }
            if (d2 > (r - 1) * (r - 1)) c = 0x0C0B12;                     /* rim */
            cell(ox + x, oy + y, c);
        }
    }
    /* Tone arm: a round pivot at the upper right, a two-cell arm, the head on the outer grooves. */
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            if (x * x + y * y <= 5) cell(55 + x, 5 + y, x * x + y * y <= 1 ? 0x6E6880 : 0xD9D4E6);
        }
    }
    for (int i = 0; i < 10; ++i) {
        cell(54 - i / 2, 7 + i, 0xA8A3B8);
        cell(55 - i / 2, 7 + i, 0xA8A3B8);
    }
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) cell(48 + x, 17 + y, 0xD9D4E6);
    }
    /* Spectrum: eight bars that dance only while playing. */
    static const uint32_t ink[BARS] = {0xB48CFF, 0xBE90F5, 0xC894EA, 0xD298DF,
                                       0xDC9CD4, 0xE6A0C9, 0xF0A4BE, 0xFAA8B3};
    for (int i = 0; i < BARS; ++i) {
        int h = 2;
        if (mu.playing) {
            float f = (float)mu.frame;
            float v = (1.0f + sinf(f * 0.9f + (float)i * 1.7f)) * (0.55f + 0.45f * sinf(f * 0.31f + (float)i * 0.8f));
            h = 3 + (int)(v * 17.0f);
        }
        if (h > 38) h = 38;
        for (int k = 0; k < h; ++k) {
            int x0 = 62 + i * 6, y0 = 45 - k;
            cell(x0, y0, ink[i]);
            cell(x0 + 1, y0, ink[i]);
            cell(x0 + 2, y0, ink[i]);
            cell(x0 + 3, y0, ink[i]);
        }
    }
    dash_pix_commit(&mu.stage);
    mu.drawn = true;
}

static void tick(lv_timer_t *t)
{
    (void)t;
    ++mu.frame;
    draw_stage();
}

void dash_music_ui_create(lv_obj_t *pane)
{
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    lv_obj_t *t = text(pane, DASH_TOOL_TITLE_X, 3, 180, 1, zh ? &dash_font_zh20 : &lv_font_montserrat_20, T_TEXT,
                       LV_TEXT_ALIGN_LEFT);
    lv_label_set_text(t, dash_tr(S_MUSIC_TITLE));
    rect(pane, 12, 38, STAGE_W, STAGE_H, T_SHADOW, T_RADIUS);
    lv_obj_t *stage_card = rect(pane, 10, 36, STAGE_W, STAGE_H, T_CARD, T_RADIUS);
    lv_obj_set_style_clip_corner(stage_card, true, 0);
    if (dash_pix_create(&mu.stage, stage_card, STAGE_W, STAGE_H)) lv_obj_set_pos(mu.stage.img, 0, 0);

    rect(pane, 12, 148, 220, 126, T_SHADOW, T_RADIUS);
    lv_obj_t *card = rect(pane, 10, 146, 220, 126, T_CARD, T_RADIUS);
    mu.title = text(card, 10, 8, 200, 2, &dash_font_zh16, T_TEXT, LV_TEXT_ALIGN_LEFT);
    mu.artist = text(card, 10, 50, 200, 1, &dash_font_zh16, T_MUTED, LV_TEXT_ALIGN_LEFT);
    mu.hint = text(card, 10, 46, 200, 4, zh ? &dash_font_zh12 : &lv_font_montserrat_12, T_MUTED,
                   LV_TEXT_ALIGN_LEFT);
    mu.badge = text(card, 10, 78, 90, 1, zh ? &dash_font_zh12 : &lv_font_montserrat_12, T_INFO, LV_TEXT_ALIGN_LEFT);
    mu.time = text(card, 100, 78, 110, 1, zh ? &dash_font_zh12 : &lv_font_montserrat_12, T_MUTED,
                   LV_TEXT_ALIGN_RIGHT);
    mu.bar = rect(card, 10, 102, BAR_W, 8, T_LINE, 3);
    mu.fill = rect(mu.bar, 0, 0, 0, 8, 0xC2A7FA, 3);
    mu.fill_w = 0;
    mu.drawn = false;
    draw_stage();
}

static void fmt_time(char *buf, size_t n, unsigned s)
{
    snprintf(buf, n, "%u:%02u", s / 60, s % 60);
}

void dash_music_ui_update(const dash_music_t *m, int64_t now)
{
    if (!mu.title) return;
    uint16_t at = 0;
    bool active = dash_music_active(m, now, &at);
    bool showable = dash_music_showable(m, now);
    show(mu.hint, !showable);
    show(mu.artist, showable);
    show(mu.badge, showable);
    show(mu.time, showable);
    show(mu.bar, showable && (m->duration_s || !active));
    if (!showable) {
        set_value(mu.title, dash_tr(S_MUSIC_IDLE));
        set_value(mu.hint, dash_tr(S_MUSIC_HINT));
    } else {
        set_value(mu.title, m->title);
        set_value(mu.artist, m->artist[0] ? m->artist : dash_tr(S_MUSIC_NO_ARTIST));
        set_value(mu.badge, m->src == DASH_MUSIC_SRC_MAC      ? "Mac"
                            : m->src == DASH_MUSIC_SRC_IPHONE ? "iPhone"
                                                              : dash_tr(S_MUSIC_SRC_OTHER));
        char buf[40], a[12], b[12];
        if (!active) {
            snprintf(buf, sizeof(buf), "%s", dash_tr(S_MUSIC_PAUSED));
            at = m->elapsed_s;
        } else if (m->duration_s) {
            fmt_time(a, sizeof(a), at);
            fmt_time(b, sizeof(b), m->duration_s);
            snprintf(buf, sizeof(buf), "%s / %s", a, b);
        } else {
            buf[0] = '\0';
        }
        set_value(mu.time, buf);
        int w = m->duration_s ? (int)((uint32_t)at * BAR_W / m->duration_s) : 0;
        if (w != mu.fill_w) {
            mu.fill_w = w;
            lv_obj_set_width(mu.fill, w);
        }
    }
    if (active != mu.playing || !mu.drawn) {
        mu.playing = active;
        if (active && !mu.timer) mu.timer = lv_timer_create(tick, FRAME_MS, NULL);
        if (!active && mu.timer) {
            lv_timer_delete(mu.timer);
            mu.timer = NULL;
        }
        draw_stage(); /* paused/idle: one still frame, no refreshes */
    }
}

void dash_music_ui_destroy(void)
{
    if (mu.timer) lv_timer_delete(mu.timer);
    dash_pix_destroy(&mu.stage);
    memset(&mu, 0, sizeof(mu));
}
