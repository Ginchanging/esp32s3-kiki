#include "dash_sign_ui.h"

#include <stdio.h>
#include <string.h>

#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_theme.h"
#include "dash_tools_ui.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh16)
LV_FONT_DECLARE(dash_font_zh20)

#define ICON 16
#define PICKS 4 /* DND, ON AIR, BRB, REST; the custom note comes over serial */
#define CUSTOM_MAX 96

typedef struct {
    const char *code;            /* big pixel title */
    dash_str_t text, short_text;
    uint32_t ink, bg;
    const char rows[ICON][ICON + 1];
} sign_t;

static const sign_t signs[DASH_SIGN_COUNT] = {
    [DASH_SIGN_DND] = {"DND", S_SIGN_DND, S_SIGN_DND_SHORT, 0xFF6B6B, 0x2A1018, {
        "................", ".....rrrrrr.....", "...rrrrrrrrrr...", "..rrrrrrrrrrrr..",
        "..rrrrrrrrrrrr..", ".rrrrrrrrrrrrrr.", ".rwwwwwwwwwwwwr.", ".rwwwwwwwwwwwwr.",
        ".rrrrrrrrrrrrrr.", "..rrrrrrrrrrrr..", "..rrrrrrrrrrrr..", "...rrrrrrrrrr...",
        ".....rrrrrr.....", "................", "................", "................"}},
    [DASH_SIGN_ONAIR] = {"ON AIR", S_SIGN_ONAIR, S_SIGN_ONAIR_SHORT, 0xFF5FA2, 0x2A0F22, {
        "................", "......SSSS......", ".....SSSSSS.....", ".....SsSSsS.....",
        ".....SSSSSS.....", ".....SsSSsS.....", "..s..SSSSSS..s..", "..s...SSSS...s..",
        "...s........s...", "....ss....ss....", "......ssss......", ".......ss.......",
        ".......ss.......", ".....ssssss.....", "................", "................"}},
    [DASH_SIGN_BRB] = {"BRB", S_SIGN_BRB, S_SIGN_BRB_SHORT, 0xFFD166, 0x2A2210, {
        "................", ".....tttttt.....", "...tt......tt...", "..t....w.....t..",
        "..t....w.....t..", ".t.....w......t.", ".t.....w......t.", ".t.....wwww...t.",
        ".t............t.", "..t..........t..", "..t..........t..", "...tt......tt...",
        ".....tttttt.....", "................", "................", "................"}},
    [DASH_SIGN_SLEEP] = {"REST", S_SIGN_SLEEP, S_SIGN_SLEEP_SHORT, 0x8FB8FF, 0x121A2E, {
        "................", "..........ZZZ...", "............Z...", "......zz...Z....",
        "....zzz...ZZZ...", "...zzz..........", "..zzz...........", "..zzz...........",
        "..zzz...........", "..zzzz......z...", "...zzzz....zz...", "....zzzzzzzz....",
        "......zzzz......", "................", "................", "................"}},
    [DASH_SIGN_CUSTOM] = {"NOTE", S_SIGN_CUSTOM, S_SIGN_CUSTOM, 0x6EC6FF, 0x0F2230, {
        "................", "..bbbbbbbbbbbb..", ".bBBBBBBBBBBBBb.", ".bBwwwwwwwwwBBb.",
        ".bBBBBBBBBBBBBb.", ".bBwwwwwwBBBBBb.", ".bBBBBBBBBBBBBb.", "..bbbbbBBbbbbb..",
        "......bBb.......", "......bb........", "................", "................",
        "................", "................", "................", "................"}},
};

static const uint32_t palette[128] = {
    ['r'] = 0xFF6B6B, ['w'] = T_TEXT, ['S'] = 0xD9D4E6, ['s'] = 0xA8A3B8, ['t'] = 0xF7B267,
    ['z'] = 0x8FB8FF, ['Z'] = 0xC9DDFF, ['b'] = 0x3D6B8E, ['B'] = T_INFO,
};

static struct {
    dash_sign_mode_t mode;
    int focus;
    char custom[CUSTOM_MAX];
    /* picker */
    lv_obj_t *cards[PICKS];
    dash_pix_t icons[PICKS];
    /* full-screen sign */
    lv_obj_t *overlay, *subtitle;
    dash_pix_t icon, title;
    uint32_t shown_at;
    unsigned shown_min;
} sign = {.focus = 0};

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

static lv_obj_t *text(lv_obj_t *p, int x, int y, int w, const lv_font_t *font, uint32_t ink, const char *s)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(ink), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, s);
    return l;
}

static void draw_icon(dash_pix_t *pix, dash_sign_mode_t mode, int scale)
{
    dash_pix_clear(pix, 0);
    dash_pix_chars(pix, signs[mode].rows[0], ICON + 1, ICON, ICON, 0, 0, scale, palette, 0);
    dash_pix_commit(pix);
}

/* ------------------------------------------------------------------ picker */

static void show_focus(void)
{
    for (int i = 0; i < PICKS; ++i) {
        if (!sign.cards[i]) continue;
        int32_t width = i == sign.focus ? 2 : 0;
        if (lv_obj_get_style_border_width(sign.cards[i], 0) != width) {
            lv_obj_set_style_border_width(sign.cards[i], width, 0);
        }
    }
}

static void card_clicked(lv_event_t *e)
{
    sign.focus = (int)(intptr_t)lv_event_get_user_data(e);
    show_focus();
    dash_sign_ui_show(lv_obj_get_screen(lv_event_get_target_obj(e)), (dash_sign_mode_t)(DASH_SIGN_DND + sign.focus));
}

void dash_sign_ui_create(lv_obj_t *pane)
{
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    const lv_font_t *body = zh ? &dash_font_zh16 : &lv_font_montserrat_14;
    lv_obj_t *title = text(pane, DASH_TOOL_TITLE_X, 3, 180, zh ? &dash_font_zh20 : &lv_font_montserrat_20,
                           T_TEXT, dash_tr(S_TOOL_SIGN));
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, 0);
    for (int i = 0; i < PICKS; ++i) {
        const sign_t *s = &signs[DASH_SIGN_DND + i];
        int x = 10 + (i % 2) * 114, y = 38 + (i / 2) * 110;
        rect(pane, x + 2, y + 2, 106, 102, T_SHADOW, T_RADIUS);
        lv_obj_t *card = sign.cards[i] = rect(pane, x, y, 106, 102, T_CARD, T_RADIUS);
        lv_obj_set_style_bg_color(card, lv_color_hex(T_LINE), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(card, lv_color_hex(T_ACCENT), 0);
        lv_obj_set_clickable(card, true);
        lv_obj_add_event_cb(card, card_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        if (dash_pix_create(&sign.icons[i], card, ICON * 2, ICON * 2)) {
            lv_obj_set_pos(sign.icons[i].img, (106 - ICON * 2) / 2, 10);
            draw_icon(&sign.icons[i], (dash_sign_mode_t)(DASH_SIGN_DND + i), 2);
        }
        text(card, 2, 48, 102, &lv_font_montserrat_14, s->ink, s->code);
        text(card, 2, 70, 102, body, T_TEXT, dash_tr(s->short_text));
    }
    lv_obj_t *hint = text(pane, 10, 262, 220, zh ? &dash_font_zh12 : &lv_font_montserrat_12, T_MUTED,
                          dash_tr(S_SIGN_HINT));
    (void)hint;
    show_focus();
}

void dash_sign_ui_turn(int steps)
{
    if (sign.overlay) return;
    sign.focus = ((sign.focus + steps) % PICKS + PICKS) % PICKS;
    show_focus();
}

void dash_sign_ui_click(void)
{
    if (sign.overlay) {
        dash_sign_ui_show(NULL, DASH_SIGN_OFF);
    } else if (sign.cards[sign.focus]) {
        dash_sign_ui_show(lv_obj_get_screen(sign.cards[sign.focus]), (dash_sign_mode_t)(DASH_SIGN_DND + sign.focus));
    }
}

/* ------------------------------------------------------------------ full screen */

static void close_overlay(void)
{
    if (sign.overlay) lv_obj_delete(sign.overlay); /* images first, then the buffers they show */
    dash_pix_destroy(&sign.icon);
    dash_pix_destroy(&sign.title);
    sign.overlay = sign.subtitle = NULL;
}

static void overlay_clicked(lv_event_t *e)
{
    (void)e;
    dash_sign_ui_show(NULL, DASH_SIGN_OFF);
}

static void update_subtitle(void)
{
    if (!sign.subtitle || sign.mode != DASH_SIGN_BRB) return;
    unsigned min = (unsigned)(lv_tick_elaps(sign.shown_at) / 60000u);
    char buf[64];
    if (min) snprintf(buf, sizeof(buf), dash_tr(S_SIGN_AWAY_FMT), min);
    else snprintf(buf, sizeof(buf), "%s", dash_tr(S_SIGN_AWAY_NOW));
    if (strcmp(lv_label_get_text(sign.subtitle), buf)) lv_label_set_text(sign.subtitle, buf);
    sign.shown_min = min;
}

static void build_overlay(lv_obj_t *scr)
{
    const sign_t *s = &signs[sign.mode];
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    lv_obj_t *o = sign.overlay = rect(scr, 0, 0, DASH_UI_W, DASH_UI_H, s->bg, 0);
    lv_obj_set_clickable(o, true);
    lv_obj_add_event_cb(o, overlay_clicked, LV_EVENT_CLICKED, NULL);
    /* A lit frame: a bright line inside a softer glow. */
    lv_obj_t *glow = rect(o, 6, 6, DASH_UI_W - 12, DASH_UI_H - 12, s->bg, 16);
    lv_obj_set_style_border_width(glow, 4, 0);
    lv_obj_set_style_border_color(glow, lv_color_hex(s->ink), 0);
    lv_obj_set_style_border_opa(glow, LV_OPA_40, 0);
    lv_obj_t *line = rect(o, 11, 11, DASH_UI_W - 22, DASH_UI_H - 22, s->bg, 12);
    lv_obj_set_style_border_width(line, 2, 0);
    lv_obj_set_style_border_color(line, lv_color_hex(s->ink), 0);

    if (dash_pix_create(&sign.icon, o, ICON * 3, ICON * 3)) {
        lv_obj_set_pos(sign.icon.img, (DASH_UI_W - ICON * 3) / 2, 34);
        draw_icon(&sign.icon, sign.mode, 3);
    }
    int title_y = 100;
    if (sign.mode != DASH_SIGN_CUSTOM || !sign.custom[0]) {
        int scale = 10;
        while (scale > 2 && dash_pix_text_width(s->code, scale) > DASH_UI_W - 44) --scale;
        int w = dash_pix_text_width(s->code, scale), shade = scale / 3 < 2 ? 2 : scale / 3;
        if (dash_pix_create(&sign.title, o, w + shade, 7 * scale + shade)) {
            lv_obj_set_pos(sign.title.img, (DASH_UI_W - w) / 2, title_y + (80 - 7 * scale) / 2);
            dash_pix_clear(&sign.title, 0);
            dash_pix_text(&sign.title, s->code, shade, shade, scale, dash_argb(T_SHADOW)); /* pixel shadow */
            dash_pix_text(&sign.title, s->code, 0, 0, scale, dash_argb(s->ink));
            dash_pix_commit(&sign.title);
        }
    }
    const char *sub = dash_tr(s->text);
    const lv_font_t *font = zh ? &dash_font_zh20 : &lv_font_montserrat_20;
    int sub_y = 200, sub_h = 2 * lv_font_get_line_height(font);
    if (sign.mode == DASH_SIGN_CUSTOM && sign.custom[0]) {
        /* Free text needs the full character set, so zh16 drawn twice as large. */
        sub = sign.custom;
        font = &dash_font_zh16;
        sub_y = 104;
        sub_h = 4 * lv_font_get_line_height(font);
    }
    lv_obj_t *l = sign.subtitle = lv_label_create(o);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(T_TEXT), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, sub);
    if (font == &dash_font_zh16) {
        lv_obj_set_size(l, 100, sub_h);
        lv_obj_set_pos(l, (DASH_UI_W - 100) / 2, sub_y);
        lv_obj_set_style_transform_pivot_x(l, 50, 0);
        lv_obj_set_style_transform_pivot_y(l, 0, 0);
        lv_obj_set_style_transform_scale(l, 512, 0);
    } else {
        lv_obj_set_size(l, DASH_UI_W - 40, sub_h);
        lv_obj_set_pos(l, 20, sub_y);
    }
    text(o, 20, DASH_UI_H - 34, DASH_UI_W - 40, zh ? &dash_font_zh12 : &lv_font_montserrat_12, T_MUTED,
         dash_tr(S_SIGN_CLOSE));
    update_subtitle();
}

void dash_sign_ui_show(lv_obj_t *scr, dash_sign_mode_t mode)
{
    if (mode <= DASH_SIGN_OFF || mode >= DASH_SIGN_COUNT) {
        sign.mode = DASH_SIGN_OFF;
        close_overlay();
        return;
    }
    bool same = mode == sign.mode && sign.overlay;
    if (mode != sign.mode) sign.shown_at = lv_tick_get(); /* BRB counts from when it went up */
    sign.mode = mode;
    if (same || !scr) return;
    close_overlay();
    if (mode >= DASH_SIGN_DND && mode < DASH_SIGN_CUSTOM) sign.focus = mode - DASH_SIGN_DND;
    show_focus();
    build_overlay(scr);
}

dash_sign_mode_t dash_sign_ui_mode(void)
{
    return sign.mode;
}

void dash_sign_ui_set_custom(const char *utf8)
{
    size_t n = strlen(utf8);
    if (n >= sizeof(sign.custom)) {
        n = sizeof(sign.custom) - 1;
        while (n && ((unsigned char)utf8[n] & 0xC0) == 0x80) --n;
    }
    memcpy(sign.custom, utf8, n);
    sign.custom[n] = '\0';
}

void dash_sign_ui_tick(void)
{
    if (sign.overlay && sign.mode == DASH_SIGN_BRB &&
        lv_tick_elaps(sign.shown_at) / 60000u != sign.shown_min) {
        update_subtitle();
    }
}

void dash_sign_ui_destroy(void)
{
    /* The screen deletes the objects; only the pixel buffers are ours. */
    for (int i = 0; i < PICKS; ++i) dash_pix_destroy(&sign.icons[i]);
    memset(sign.cards, 0, sizeof(sign.cards));
    dash_pix_destroy(&sign.icon);
    dash_pix_destroy(&sign.title);
    sign.overlay = sign.subtitle = NULL;
}
