#include "dash_cc_ui.h"

#include <stdio.h>
#include <string.h>

#include "dash_arcade_ui.h"
#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_theme.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh16)

#define TOP_H 24 /* dash_ui.c: the top bar stays visible above the panel */
#define PANEL_H (DASH_UI_H - TOP_H)
#define PANEL_BG 0x110F18
#define TRACK 0x2A2638
#define INK_ON_FILL 0x2A2638
#define CELL 2 /* the bars are drawn in 2x2 "pixels", like the music stage */
#define BAR_W 84
#define BAR_H 188
#define BAR_CW (BAR_W / CELL)
#define BAR_CH (BAR_H / CELL)
#define BAR_R 10 /* corner radius, in cells */
#define ICON_CELL 3
#define BAR_Y 14
#define NAME_Y (BAR_Y + BAR_H + 6)
#define CARD_X 28
#define CARD_Y 238
#define CARD_W 184
#define CARD_H 44
#define STEP 5
#define IDLE_MS 15000u
#define COMMIT_MS 400u
#define ACTIVE_MS 1500u
#define ANIM_MS 180
#define SENTINEL 0xFF010203u /* drawn first, then recoloured per row */

enum { BAR_BRIGHT, BAR_VOLUME, BARS };
static const int bar_x[BARS] = {28, 128};

static struct {
    /* kept while closed */
    int bl, vol;
    bool muted, link;
    dash_ui_volume_cb_t vol_cb;
    dash_ui_brightness_cb_t bl_cb;
    /* objects, only while open */
    lv_obj_t *clip, *panel, *name[BARS], *card, *chip, *chip_icon, *chip_text, *link_dot, *link_text;
    dash_pix_t bar[BARS];
    uint32_t drawn_key[BARS];
    lv_timer_t *idle_timer, *commit_timer;
    uint32_t last_input, active_until[BARS];
    int drag_y0, drag_v0;
    bool dragging, drag_moved, pending[BARS];
} cc = {.bl = 100, .vol = DASH_CC_VOLUME_DEFAULT};

/* ------------------------------------------------------------------ helpers */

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

static lv_obj_t *text(lv_obj_t *p, int x, int y, int w, const lv_font_t *font, uint32_t ink, lv_text_align_t align)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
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

static void set_ink(lv_obj_t *l, uint32_t c)
{
    if (l && !lv_color_eq(lv_obj_get_style_text_color(l, 0), lv_color_hex(c))) {
        lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    }
}

static void set_bg(lv_obj_t *o, uint32_t c)
{
    if (o && !lv_color_eq(lv_obj_get_style_bg_color(o, 0), lv_color_hex(c))) {
        lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
    }
}

static bool zh(void)
{
    return dash_i18n_get() == DASH_LANG_ZH;
}

static int clamp_level(int bar, int v)
{
    int lo = bar == BAR_BRIGHT ? DASH_CC_BRIGHTNESS_MIN : 0;
    v = (v + STEP / 2) / STEP * STEP;
    return v < lo ? lo : v > 100 ? 100 : v;
}

static int level(int bar)
{
    return bar == BAR_BRIGHT ? cc.bl : cc.vol;
}

static uint32_t now_ms(void)
{
    return lv_tick_get();
}

/* ------------------------------------------------------------------ drawing */

/* Speaker: a cone and 0..3 waves, or a cross when nothing is heard. 10 x 8 cells. */
static void speaker_art(char rows[8][11], int waves, bool cross)
{
    static const char cone[8][5] = {"...#", "..##", "####", "####", "####", "####", "..##", "...#"};
    for (int r = 0; r < 8; ++r) {
        memset(rows[r], '.', 10);
        rows[r][10] = '\0';
        memcpy(rows[r], cone[r], 4);
    }
    if (cross) {
        static const int xs[5][2] = {{5, 9}, {6, 8}, {7, 7}, {6, 8}, {5, 9}};
        for (int i = 0; i < 5; ++i) rows[2 + i][xs[i][0]] = rows[2 + i][xs[i][1]] = '#';
        return;
    }
    if (waves >= 1) rows[3][5] = rows[4][5] = '#';
    if (waves >= 2) {
        rows[1][6] = rows[6][6] = '#';
        for (int r = 2; r <= 5; ++r) rows[r][7] = '#';
    }
    if (waves >= 3) {
        rows[0][8] = rows[7][8] = '#';
        for (int r = 1; r <= 6; ++r) rows[r][9] = '#';
    }
}

/* Sun: a big one with long rays when bright, a small one when dim. 9 x 9 cells. */
static const char sun_hi[9][10] = {"#...#...#", ".........", "...###...", "..#####..", "#.#####.#",
                                   "..#####..", "...###...", ".........", "#...#...#"};
static const char sun_lo[9][10] = {".........", "....#....", ".........", "...###...", ".#.###.#.",
                                   "...###...", ".........", "....#....", "........."};

static void art(dash_pix_t *p, const char *rows, int stride, int w, int h, int x, int y)
{
    static const uint32_t palette[128] = {['#'] = SENTINEL & 0xFFFFFFu};
    dash_pix_chars(p, rows, stride, w, h, x, y, ICON_CELL, palette, 0);
}

/* Sentinel pixels become dark on the fill and light on the track, like iOS. */
static void recolour(dash_pix_t *p, int fill_top, uint32_t on_track, uint32_t on_fill)
{
    for (int y = 0; y < p->h; ++y) {
        uint32_t ink = y >= fill_top ? on_fill : on_track;
        uint32_t *row = p->px + (size_t)y * (size_t)p->w;
        for (int x = 0; x < p->w; ++x) {
            if (row[x] == SENTINEL) row[x] = ink;
        }
    }
}

/* Stepped rounded corners: how many cells row r is inset. */
static int corner_inset(int r)
{
    static const int inset[BAR_R] = {4, 2, 2, 1, 1, 0, 0, 0, 0, 0};
    if (r < BAR_R) return inset[r];
    if (r >= BAR_CH - BAR_R) return inset[BAR_CH - 1 - r];
    return 0;
}

static void draw_bar(int bar, bool force)
{
    dash_pix_t *p = &cc.bar[bar];
    if (!p->px) return;
    int v = level(bar);
    bool grey = bar == BAR_VOLUME && cc.muted;
    uint32_t key = (uint32_t)v | (grey ? 0x100u : 0) | (zh() ? 0x200u : 0);
    if (!force && key == cc.drawn_key[bar]) return;
    cc.drawn_key[bar] = key;

    int fill_cells = (v * BAR_CH + 50) / 100;
    if (v > 0 && fill_cells < 1) fill_cells = 1;
    int fill_top_cell = BAR_CH - fill_cells;
    uint32_t fill = dash_argb(grey ? T_GREY : T_TEXT);
    dash_pix_clear(p, 0);
    for (int r = 0; r < BAR_CH; ++r) {
        int in = corner_inset(r);
        dash_pix_rect(p, in * CELL, r * CELL, (BAR_CW - 2 * in) * CELL, CELL, r >= fill_top_cell ? fill : dash_argb(TRACK));
    }
    int fill_top = fill_top_cell * CELL;

    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", v);
    int tw = dash_pix_text_width(pct, 2);
    dash_pix_text(p, pct, (BAR_W - tw) / 2, 14, 2, SENTINEL);

    int icon_y = BAR_H - 16 - 9 * ICON_CELL;
    if (bar == BAR_BRIGHT) {
        const char *rows = v >= 50 ? &sun_hi[0][0] : &sun_lo[0][0];
        art(p, rows, 10, 9, 9, (BAR_W - 9 * ICON_CELL) / 2, icon_y);
    } else {
        char rows[8][11];
        bool silent = cc.muted || v == 0;
        speaker_art(rows, v < 34 ? 1 : v < 67 ? 2 : 3, silent);
        art(p, &rows[0][0], 11, 10, 8, (BAR_W - 10 * ICON_CELL) / 2, icon_y + ICON_CELL);
    }
    recolour(p, fill_top, dash_argb(T_TEXT), dash_argb(INK_ON_FILL));
    dash_pix_commit(p);
}

static void sync_labels(void)
{
    if (!cc.panel) return;
    uint32_t now = now_ms();
    for (int i = 0; i < BARS; ++i) {
        bool active = (int32_t)(cc.active_until[i] - now) > 0;
        set_ink(cc.name[i], active ? T_ACCENT : T_MUTED);
    }
    bool silent = !dash_cc_ui_audible();
    set_bg(cc.chip, silent ? T_BAD : T_LINE);
    set_ink(cc.chip_icon, silent ? T_BG : T_TEXT);
    set_ink(cc.chip_text, silent ? T_BG : T_TEXT);
    set_value(cc.chip_icon, silent ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);
    set_value(cc.chip_text, dash_tr(silent ? S_CC_MUTED : S_CC_MUTE));
    set_bg(cc.link_dot, cc.link ? T_GOOD : T_GREY);
    set_value(cc.link_text, dash_tr(cc.link ? S_CC_SPEAKER_ON : S_CC_SPEAKER_OFF));
}

static void redraw(void)
{
    for (int i = 0; i < BARS; ++i) draw_bar(i, false);
    sync_labels();
}

/* ------------------------------------------------------------------ levels */

static void report(int bar, bool commit)
{
    if (bar == BAR_BRIGHT) {
        if (cc.bl_cb) cc.bl_cb(cc.bl, commit);
    } else {
        if (cc.vol_cb) cc.vol_cb(cc.vol, cc.muted, commit);
        dash_arcade_ui_levels_changed();
    }
}

/* A user change: the volume also unmutes. Returns false when nothing changed. */
static bool set_level(int bar, int v)
{
    v = clamp_level(bar, v);
    if (bar == BAR_BRIGHT) {
        if (v == cc.bl) return false;
        cc.bl = v;
    } else {
        if (v == cc.vol && !cc.muted) return false;
        cc.vol = v;
        cc.muted = false;
    }
    cc.active_until[bar] = now_ms() + ACTIVE_MS;
    report(bar, false);
    redraw();
    return true;
}

static void commit_pending(void)
{
    if (cc.commit_timer) {
        lv_timer_delete(cc.commit_timer);
        cc.commit_timer = NULL;
    }
    for (int i = 0; i < BARS; ++i) {
        if (!cc.pending[i]) continue;
        cc.pending[i] = false;
        report(i, true);
    }
}

static void commit_due(lv_timer_t *t)
{
    (void)t;
    cc.commit_timer = NULL; /* one-shot: deleted by LVGL */
    commit_pending();
}

static void commit_later(int bar)
{
    cc.pending[bar] = true;
    if (cc.commit_timer) {
        lv_timer_reset(cc.commit_timer);
        return;
    }
    cc.commit_timer = lv_timer_create(commit_due, COMMIT_MS, NULL);
    if (cc.commit_timer) lv_timer_set_repeat_count(cc.commit_timer, 1);
    else commit_pending();
}

/* ------------------------------------------------------------------ events */

static void touched(void)
{
    cc.last_input = now_ms();
}

static void bar_event(lv_event_t *e)
{
    int bar = (int)(intptr_t)lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (!cc.panel || !indev) return;
    touched();
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) {
        cc.dragging = true;
        cc.drag_moved = false;
        cc.drag_y0 = p.y;
        cc.drag_v0 = level(bar);
        cc.active_until[bar] = now_ms() + ACTIVE_MS;
        sync_labels();
    } else if (code == LV_EVENT_PRESSING && cc.dragging) {
        /* Relative, like iOS: a touch alone never jumps the level. */
        int v = cc.drag_v0 + (cc.drag_y0 - (int)p.y) * 100 / BAR_H;
        if (clamp_level(bar, v) != level(bar) || (bar == BAR_VOLUME && cc.muted && v != cc.drag_v0)) {
            if (set_level(bar, v)) cc.drag_moved = true;
        }
        cc.active_until[bar] = now_ms() + ACTIVE_MS;
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && cc.dragging) {
        cc.dragging = false;
        if (cc.drag_moved) report(bar, true);
        cc.active_until[bar] = now_ms() + ACTIVE_MS / 2;
        sync_labels();
    }
}

static void card_clicked(lv_event_t *e)
{
    (void)e;
    if (!cc.panel) return;
    touched();
    dash_cc_ui_toggle_mute();
}

static void panel_clicked(lv_event_t *e)
{
    (void)e;
    if (cc.panel) dash_cc_ui_close(true);
}

static void panel_gesture(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    lv_indev_wait_release(indev); /* no tap at the end of a swipe */
    if (cc.panel && dir == LV_DIR_TOP) dash_cc_ui_close(true);
}

static void panel_pressed(lv_event_t *e)
{
    (void)e;
    touched();
}

static void idle_check(lv_timer_t *t)
{
    (void)t;
    if (!cc.panel) return;
    if (lv_tick_elaps(cc.last_input) >= IDLE_MS && !cc.dragging) {
        dash_cc_ui_close(true);
        return;
    }
    sync_labels(); /* the accent on a name fades back */
}

/* ------------------------------------------------------------------ open / close */

static void anim_y(void *obj, int32_t v)
{
    lv_obj_set_y((lv_obj_t *)obj, v);
}

/* LVGL removes a finished animation before this runs, so deleting its object is safe. */
static void closed_anim_done(lv_anim_t *a)
{
    lv_obj_delete(lv_obj_get_parent((lv_obj_t *)a->var));
}

/* The bars of a panel sliding away: their images now show these descriptors, so a panel
 * opened meanwhile can reuse cc.bar. */
typedef struct {
    dash_pix_t bar[BARS];
} closing_t;

/* Runs after closed_anim_done, or when the screen goes first (language rebuild): the bar
 * images are gone either way, so their pixels can go too. */
static void closed_anim_deleted(lv_anim_t *a)
{
    closing_t *closing = (closing_t *)lv_anim_get_user_data(a);
    for (int i = 0; i < BARS; ++i) dash_pix_free(closing->bar[i].px);
    lv_free(closing);
}

static void slide(lv_obj_t *panel, int32_t from, int32_t to, closing_t *closing_px)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, panel);
    lv_anim_set_exec_cb(&a, anim_y);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ANIM_MS);
    lv_anim_set_path_cb(&a, closing_px ? lv_anim_path_ease_in : lv_anim_path_ease_out);
    if (closing_px) {
        lv_anim_set_user_data(&a, closing_px);
        lv_anim_set_completed_cb(&a, closed_anim_done);
        lv_anim_set_deleted_cb(&a, closed_anim_deleted);
    }
    lv_anim_start(&a);
}

static void build_panel(lv_obj_t *p)
{
    const lv_font_t *body = zh() ? &dash_font_zh16 : &lv_font_montserrat_14;
    const lv_font_t *small = zh() ? &dash_font_zh12 : &lv_font_montserrat_12;
    static const dash_str_t names[BARS] = {S_CC_BRIGHTNESS, S_CC_VOLUME};
    for (int i = 0; i < BARS; ++i) {
        cc.drawn_key[i] = UINT32_MAX;
        if (dash_pix_create(&cc.bar[i], p, BAR_W, BAR_H)) {
            lv_obj_t *img = cc.bar[i].img;
            lv_obj_set_pos(img, bar_x[i], BAR_Y);
            lv_obj_set_clickable(img, true);
            lv_obj_set_gesture_bubble(img, false); /* dragging a bar never closes the panel */
            lv_obj_add_event_cb(img, bar_event, LV_EVENT_PRESSED, (void *)(intptr_t)i);
            lv_obj_add_event_cb(img, bar_event, LV_EVENT_PRESSING, (void *)(intptr_t)i);
            lv_obj_add_event_cb(img, bar_event, LV_EVENT_RELEASED, (void *)(intptr_t)i);
            lv_obj_add_event_cb(img, bar_event, LV_EVENT_PRESS_LOST, (void *)(intptr_t)i);
        }
        cc.name[i] = text(p, bar_x[i] - 8, NAME_Y, BAR_W + 16, body, T_MUTED, LV_TEXT_ALIGN_CENTER);
        lv_label_set_text(cc.name[i], dash_tr(names[i]));
    }
    lv_obj_t *card = cc.card = rect(p, CARD_X, CARD_Y, CARD_W, CARD_H, T_CARD, T_RADIUS);
    lv_obj_set_style_bg_color(card, lv_color_hex(T_LINE), LV_STATE_PRESSED);
    lv_obj_set_clickable(card, true);
    lv_obj_add_event_cb(card, card_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(card, panel_pressed, LV_EVENT_PRESSED, NULL);
    cc.chip = rect(card, 6, 6, 84, 32, T_LINE, 16);
    cc.chip_icon = text(cc.chip, 8, 8, 20, &lv_font_montserrat_16, T_TEXT, LV_TEXT_ALIGN_CENTER);
    cc.chip_text = text(cc.chip, 30, (32 - lv_font_get_line_height(body)) / 2, 52, body, T_TEXT, LV_TEXT_ALIGN_LEFT);
    cc.link_dot = rect(card, 100, 18, 8, 8, T_GREY, LV_RADIUS_CIRCLE);
    cc.link_text = text(card, 112, (CARD_H - lv_font_get_line_height(small)) / 2, CARD_W - 116, small, T_MUTED,
                        LV_TEXT_ALIGN_LEFT);
}

void dash_cc_ui_open(lv_obj_t *scr, bool anim)
{
    if (cc.clip || !scr) return;
    /* A transparent frame below the top bar clips the panel while it slides out from under it. */
    lv_obj_t *clip = cc.clip = lv_obj_create(scr);
    lv_obj_remove_style_all(clip);
    lv_obj_set_pos(clip, 0, TOP_H);
    lv_obj_set_size(clip, DASH_UI_W, PANEL_H);
    lv_obj_set_clickable(clip, false);
    lv_obj_set_scrollable(clip, false);
    lv_obj_t *p = cc.panel = rect(clip, 0, anim ? -PANEL_H : 0, DASH_UI_W, PANEL_H, PANEL_BG, 0);
    lv_obj_set_clickable(p, true);
    lv_obj_set_gesture_bubble(p, false); /* swipes here close it; they never turn the page */
    lv_obj_add_event_cb(p, panel_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(p, panel_gesture, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(p, panel_pressed, LV_EVENT_PRESSED, NULL);
    build_panel(p);
    for (int i = 0; i < BARS; ++i) draw_bar(i, true);
    sync_labels();
    touched();
    cc.idle_timer = lv_timer_create(idle_check, 500, NULL);
    if (anim) slide(p, -PANEL_H, 0, NULL);
}

static void forget(void)
{
    if (cc.idle_timer) lv_timer_delete(cc.idle_timer);
    cc.idle_timer = NULL;
    commit_pending();
    cc.dragging = false;
    for (int i = 0; i < BARS; ++i) dash_pix_destroy(&cc.bar[i]);
    cc.clip = cc.panel = cc.card = cc.chip = cc.chip_icon = cc.chip_text = cc.link_dot = cc.link_text = NULL;
    memset(cc.name, 0, sizeof(cc.name));
}

void dash_cc_ui_close(bool anim)
{
    if (!cc.clip) return;
    lv_obj_t *clip = cc.clip, *panel = cc.panel;
    closing_t *closing_px = anim && panel ? lv_malloc(sizeof(closing_t)) : NULL;
    if (closing_px) {
        /* The bars keep showing while the panel slides away; the animation frees them. */
        for (int i = 0; i < BARS; ++i) {
            closing_px->bar[i] = cc.bar[i];
            if (cc.bar[i].img) lv_image_set_src(cc.bar[i].img, &closing_px->bar[i].dsc);
            memset(&cc.bar[i], 0, sizeof(cc.bar[i]));
        }
        forget();
        lv_obj_set_clickable(panel, false);
        slide(panel, lv_obj_get_y(panel), -PANEL_H, closing_px);
        return;
    }
    lv_obj_delete(clip); /* images first, then the buffers they show */
    forget();
}

bool dash_cc_ui_is_open(void)
{
    return cc.clip != NULL;
}

bool dash_cc_ui_destroy(void)
{
    bool was_open = cc.clip != NULL;
    forget(); /* the objects went with their screen */
    return was_open;
}

void dash_cc_ui_update(const dash_state_t *st)
{
    cc.link = st->ext_link;
    sync_labels();
}

void dash_cc_ui_turn(int steps, bool brightness)
{
    int bar = brightness ? BAR_BRIGHT : BAR_VOLUME;
    if (!steps) return;
    touched();
    if (bar == BAR_VOLUME && cc.muted) {
        if (steps < 0) return; /* already silent */
        cc.muted = false;
        if (!set_level(bar, cc.vol + steps * STEP)) { /* already at 100 %: only the mute changed */
            cc.active_until[bar] = now_ms() + ACTIVE_MS;
            report(bar, false);
            redraw();
        }
    } else if (!set_level(bar, level(bar) + steps * STEP)) {
        cc.active_until[bar] = now_ms() + ACTIVE_MS;
        sync_labels();
        return;
    }
    commit_later(bar);
}

/* ------------------------------------------------------------------ levels API */

void dash_cc_ui_set_volume_cb(dash_ui_volume_cb_t cb)
{
    cc.vol_cb = cb;
}

void dash_cc_ui_set_brightness_cb(dash_ui_brightness_cb_t cb)
{
    cc.bl_cb = cb;
}

void dash_cc_ui_restore(int brightness, int volume, bool muted)
{
    cc.bl = clamp_level(BAR_BRIGHT, brightness);
    cc.vol = clamp_level(BAR_VOLUME, volume);
    cc.muted = muted;
    redraw();
    dash_arcade_ui_levels_changed();
}

void dash_cc_ui_set_brightness(int percent)
{
    cc.bl = clamp_level(BAR_BRIGHT, percent);
    redraw();
}

void dash_cc_ui_set_volume(int volume, bool muted)
{
    cc.vol = clamp_level(BAR_VOLUME, volume);
    cc.muted = muted;
    report(BAR_VOLUME, true);
    redraw();
}

int dash_cc_ui_volume(bool *muted)
{
    if (muted) *muted = cc.muted;
    return cc.vol;
}

bool dash_cc_ui_audible(void)
{
    return !cc.muted && cc.vol > 0;
}

void dash_cc_ui_toggle_mute(void)
{
    if (dash_cc_ui_audible()) {
        cc.muted = true;
    } else {
        cc.muted = false;
        if (cc.vol == 0) cc.vol = DASH_CC_VOLUME_DEFAULT;
    }
    cc.active_until[BAR_VOLUME] = now_ms() + ACTIVE_MS;
    report(BAR_VOLUME, true);
    redraw();
}
