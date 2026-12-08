#include "dash_cc_ui.h"
#include "dash_music_ui.h"

#include <stdio.h>
#include <string.h>

#include "dash_arcade_ui.h"
#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_theme.h"
#include "dash_tools_ui.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh16)

#define TOP_H 24 /* dash_ui.c: the top bar stays visible above the panel */
#define PANEL_H (DASH_UI_H - TOP_H)
#define PANEL_BG 0x110F18
#define TRACK 0x2A2638
#define INK_ON_FILL 0x2A2638
#define CELL 2 /* the bars are drawn in 2x2 "pixels", like the music stage */
#define COL_X0 28
#define COL_X1 128
#define COL_W 84
#define MUSIC_Y 10
#define MUSIC_H 52
#define BAR_W COL_W
#define BAR_H 144
#define BAR_CW (BAR_W / CELL)
#define BAR_CH (BAR_H / CELL)
#define BAR_R 10 /* corner radius, in cells */
#define ICON_CELL 3
#define BAR_Y 72
#define NAME_Y (BAR_Y + BAR_H + 4)
#define TILE_Y 246
#define TILE_H 40
#define ROW_X 16
#define ROW_W (DASH_UI_W - 2 * ROW_X)
#define ROW_H 52
#define ROW_Y0 52
#define ROW_GAP 6
#define GLYPH 9 /* small pixel icons: 9 x 9 cells at CELL */
#define STEP 5
#define IDLE_MS 15000u
#define COMMIT_MS 400u
#define ACTIVE_MS 1500u
#define ANIM_MS 180
#define SENTINEL 0xFF010203u /* drawn first, then recoloured per row */

enum { BAR_BRIGHT, BAR_VOLUME, BARS };
enum { ROW_QUIET, ROW_SLEEP, ROW_SIGN, ROW_CLOCK, ROWS };
static const int bar_x[BARS] = {COL_X0, COL_X1};

typedef struct {
    lv_obj_t *box, *title, *sub, *mark;
    dash_pix_t icon;
} focus_row_t;

static struct {
    /* kept while closed */
    int bl, vol;
    bool muted, link, clock_valid;
    int64_t now;
    dash_music_t music;
    dash_focus_state_t focus;
    dash_focus_t focus_shown; /* last mode reported to the hook */
    dash_ui_volume_cb_t vol_cb;
    dash_ui_brightness_cb_t bl_cb;
    dash_ui_focus_cb_t focus_cb;
    dash_cc_focus_hook_t focus_hook;
    /* objects, only while open */
    lv_obj_t *clip, *panel, *main, *list, *name[BARS];
    lv_obj_t *music_box, *music_title, *music_artist, *music_state;
    lv_obj_t *focus_tile, *focus_text, *mute_tile, *mute_icon, *mute_text;
    dash_pix_t bar[BARS], focus_icon;
    focus_row_t rows[ROWS];
    uint32_t drawn_key[BARS], focus_icon_key;
    lv_timer_t *idle_timer, *commit_timer;
    uint32_t last_input, active_until[BARS];
    int drag_y0, drag_v0, row_focus;
    bool dragging, drag_moved, pending[BARS], list_shown;
    bool idle_held;
} cc = {
    .bl = 100,
    .vol = DASH_CC_VOLUME_DEFAULT,
    .focus = {.version = DASH_FOCUS_VERSION, .from_min = DASH_FOCUS_FROM_DEFAULT, .to_min = DASH_FOCUS_TO_DEFAULT},
};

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

/* A transparent full-panel layer: taps on its empty parts reach the panel (and close it). */
static lv_obj_t *layer(lv_obj_t *p)
{
    lv_obj_t *o = rect(p, 0, 0, DASH_UI_W, PANEL_H, 0, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    return o;
}

/* A tappable card that darkens while pressed. */
static lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, lv_event_cb_t cb, void *user)
{
    lv_obj_t *o = rect(p, x, y, w, h, T_CARD, T_RADIUS);
    lv_obj_set_style_bg_color(o, lv_color_hex(T_LINE), LV_STATE_PRESSED);
    lv_obj_set_clickable(o, true);
    lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, user);
    return o;
}

static lv_obj_t *text(lv_obj_t *p, int x, int y, int w, const lv_font_t *font, uint32_t ink, lv_text_align_t align)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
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

static void show(lv_obj_t *o, bool visible)
{
    if (o && lv_obj_is_hidden(o) == visible) lv_obj_set_hidden(o, !visible);
}

static bool zh(void)
{
    return dash_i18n_get() == DASH_LANG_ZH;
}

static const lv_font_t *body_font(void)
{
    return zh() ? &dash_font_zh16 : &lv_font_montserrat_14;
}

static const lv_font_t *small_font(void)
{
    return zh() ? &dash_font_zh12 : &lv_font_montserrat_12;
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

/* ------------------------------------------------------------------ pixel art */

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
/* Focus glyphs, 9 x 9 cells: a crescent (quiet), "Zz" (sleep), a no-entry sign (status sign), a clock. */
static const char moon_art[9][10] = {"...###...", ".####....", ".###.....", "###......", "###......",
                                     "###......", ".###.....", ".####....", "...###..."};
static const char sleep_art[9][10] = {"#####....", "...#.....", "..#......", ".#.......", "#####....",
                                      ".....###.", "......#..", ".....#...", ".....###."};
static const char sign_art[9][10] = {"..#####..", ".#######.", "#########", "#.......#", "#.......#",
                                     "#.......#", "#########", ".#######.", "..#####.."};
static const char clock_art[9][10] = {"..#####..", ".#.....#.", "#...#...#", "#...#...#", "#...###.#",
                                      "#.......#", "#.......#", ".#.....#.", "..#####.."};

static void art(dash_pix_t *p, const char *rows, int stride, int w, int h, int x, int y, int cell, uint32_t rgb)
{
    uint32_t palette[128] = {0};
    palette['#'] = rgb & 0xFFFFFFu;
    dash_pix_chars(p, rows, stride, w, h, x, y, cell, palette, 0);
}

static void draw_glyph(dash_pix_t *p, const char rows[9][10], uint32_t rgb)
{
    if (!p->px) return;
    dash_pix_clear(p, 0);
    art(p, &rows[0][0], 10, GLYPH, GLYPH, 0, 0, CELL, rgb);
    dash_pix_commit(p);
}

static bool glyph(dash_pix_t *p, lv_obj_t *parent, int x, int y)
{
    if (!dash_pix_create(p, parent, GLYPH * CELL, GLYPH * CELL)) return false;
    lv_obj_set_pos(p->img, x, y);
    lv_obj_set_clickable(p->img, false);
    return true;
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
    dash_pix_text(p, pct, (BAR_W - tw) / 2, 12, 2, SENTINEL);

    int icon_y = BAR_H - 12 - 9 * ICON_CELL;
    if (bar == BAR_BRIGHT) {
        const char *rows = v >= 50 ? &sun_hi[0][0] : &sun_lo[0][0];
        art(p, rows, 10, 9, 9, (BAR_W - 9 * ICON_CELL) / 2, icon_y, ICON_CELL, SENTINEL);
    } else {
        char rows[8][11];
        bool silent = cc.muted || v == 0;
        speaker_art(rows, v < 34 ? 1 : v < 67 ? 2 : 3, silent);
        art(p, &rows[0][0], 11, 10, 8, (BAR_W - 10 * ICON_CELL) / 2, icon_y + ICON_CELL, ICON_CELL, SENTINEL);
    }
    recolour(p, fill_top, dash_argb(T_TEXT), dash_argb(INK_ON_FILL));
    dash_pix_commit(p);
}

/* ------------------------------------------------------------------ labels */

static dash_str_t focus_name(dash_focus_t mode, bool tile)
{
    if (mode == DASH_FOCUS_QUIET) return tile ? S_CC_QUIET_SHORT : S_CC_QUIET;
    if (mode == DASH_FOCUS_SLEEP) return S_CC_SLEEP;
    return tile ? S_CC_FOCUS_SHORT : S_CC_FOCUS;
}

static void sync_music(void)
{
    if (!cc.music_box) return;
    bool on = cc.now && dash_music_showable(&cc.music, cc.now);
    set_value(cc.music_title, on ? cc.music.title : dash_tr(S_CC_MUSIC_IDLE));
    set_ink(cc.music_title, on ? T_TEXT : T_MUTED);
    int y = on ? 6 : (MUSIC_H - lv_font_get_line_height(&dash_font_zh16)) / 2; /* alone: centred */
    if (lv_obj_get_y(cc.music_title) != y) lv_obj_set_y(cc.music_title, y);
    set_value(cc.music_artist, on ? (cc.music.artist[0] ? cc.music.artist : dash_tr(S_MUSIC_NO_ARTIST)) : "");
    /* The speaker's record gets a real play / pause button; the Mac's song only a state mark. */
    const bool kiki = on && cc.music.src == DASH_MUSIC_SRC_KIKI;
    const bool playing = on && dash_music_active(&cc.music, cc.now, NULL);
    set_value(cc.music_state, !on ? "" : kiki ? (playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY)
                                         : (playing ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE));
    if (lv_obj_is_clickable(cc.music_state) != kiki) {
        lv_obj_set_clickable(cc.music_state, kiki);
        lv_obj_set_style_bg_opa(cc.music_state, kiki ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_width(cc.music_title, kiki ? 80 : 96);
        lv_obj_set_width(cc.music_artist, kiki ? 80 : 96);
        set_ink(cc.music_state, kiki ? T_TEXT : T_MUTED);
    }
}

static void sync_focus(void)
{
    if (!cc.panel) return;
    dash_focus_t mode = dash_cc_ui_focus();
    bool on = mode != DASH_FOCUS_OFF;
    set_bg(cc.focus_tile, on ? T_INFO : T_CARD);
    set_ink(cc.focus_text, on ? T_BG : T_TEXT);
    set_value(cc.focus_text, dash_tr(focus_name(mode, true)));
    uint32_t key = (uint32_t)mode | (on ? 0x10u : 0);
    if (key != cc.focus_icon_key) {
        cc.focus_icon_key = key;
        draw_glyph(&cc.focus_icon, mode == DASH_FOCUS_SLEEP ? sleep_art : moon_art, on ? T_BG : T_INFO);
    }
    char sub[64];
    if (dash_focus_has_window(&cc.focus)) {
        snprintf(sub, sizeof(sub), dash_tr(S_CC_SLEEP_SUB_FMT), cc.focus.from_min / 60, cc.focus.from_min % 60,
                 cc.focus.to_min / 60, cc.focus.to_min % 60);
    } else {
        snprintf(sub, sizeof(sub), "%s", dash_tr(S_CC_SLEEP_SUB_MANUAL));
    }
    set_value(cc.rows[ROW_SLEEP].sub, sub);
    for (int i = ROW_QUIET; i <= ROW_SLEEP; ++i) {
        bool active = mode == (i == ROW_QUIET ? DASH_FOCUS_QUIET : DASH_FOCUS_SLEEP);
        set_value(cc.rows[i].mark, active ? LV_SYMBOL_OK : "");
        set_ink(cc.rows[i].title, active ? T_INFO : T_TEXT);
    }
}

static void sync_labels(void)
{
    if (!cc.panel) return;
    uint32_t now = now_ms();
    for (int i = 0; i < BARS; ++i) {
        bool active = (int32_t)(cc.active_until[i] - now) > 0;
        set_ink(cc.name[i], active ? T_ACCENT : i == BAR_VOLUME && !cc.link ? T_WARN : T_MUTED);
    }
    /* The speaker is on the extension: say so where the volume is set. */
    set_value(cc.name[BAR_VOLUME], dash_tr(cc.link ? S_CC_VOLUME : S_CC_SPEAKER_OFF));
    bool silent = !dash_cc_ui_audible();
    set_bg(cc.mute_tile, silent ? T_BAD : T_CARD);
    set_ink(cc.mute_icon, silent ? T_BG : T_TEXT);
    set_ink(cc.mute_text, silent ? T_BG : T_TEXT);
    set_value(cc.mute_icon, silent ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);
    set_value(cc.mute_text, dash_tr(silent ? S_CC_MUTED : S_CC_MUTE));
    sync_music();
    sync_focus();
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

/* ------------------------------------------------------------------ focus */

static void focus_report(bool by_hand)
{
    dash_focus_t mode = dash_cc_ui_focus();
    if (mode != cc.focus_shown || by_hand) {
        cc.focus_shown = mode;
        if (cc.focus_hook) cc.focus_hook(mode, by_hand);
    }
    sync_focus();
}

static void show_list(bool on)
{
    if (!cc.panel) return;
    dash_menu_focus_clear();
    cc.list_shown = on;
    cc.row_focus = -1;
    show(cc.main, !on);
    show(cc.list, on);
    sync_focus();
}

/* Leaving the panel from inside one of its own events: do it after the event. */
static void open_tool_async(void *tool)
{
    dash_cc_ui_close(false);
    dash_ui_open_tool((dash_tool_t)(intptr_t)tool);
}

static void sleep_async(void *arg)
{
    (void)arg;
    dash_cc_ui_close(false);
    dash_cc_ui_focus_choose(DASH_FOCUS_SLEEP);
}

static void clock_async(void *arg)
{
    (void)arg;
    dash_cc_ui_close(false);
    dash_ui_clock_open();
}

static void pick_row(int row)
{
    dash_focus_t mode = dash_cc_ui_focus();
    switch (row) {
    case ROW_QUIET: dash_cc_ui_focus_choose(mode == DASH_FOCUS_QUIET ? DASH_FOCUS_OFF : DASH_FOCUS_QUIET); break;
    case ROW_SLEEP:
        if (mode == DASH_FOCUS_SLEEP) dash_cc_ui_focus_choose(DASH_FOCUS_OFF);
        else lv_async_call(sleep_async, NULL); /* the panel goes and the screen turns off */
        break;
    case ROW_SIGN: lv_async_call(open_tool_async, (void *)(intptr_t)DASH_TOOL_SIGN); break;
    case ROW_CLOCK: lv_async_call(clock_async, NULL); break;
    default: break;
    }
}

/* ------------------------------------------------------------------ events */

static void touched(void)
{
    cc.last_input = now_ms();
}

void dash_cc_ui_hold_idle(bool hold)
{
    cc.idle_held = hold;
    if (!hold) touched();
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

static void mute_clicked(lv_event_t *e)
{
    (void)e;
    if (!cc.panel) return;
    touched();
    dash_cc_ui_toggle_mute();
}

static void music_state_clicked(lv_event_t *e)
{
    (void)e;
    if (!cc.panel) return;
    touched();
    dash_music_ui_player(DASH_PLAYER_TOGGLE, -1);
}

static void music_clicked(lv_event_t *e)
{
    (void)e;
    if (!cc.panel || !cc.now || !dash_music_showable(&cc.music, cc.now)) return;
    lv_async_call(open_tool_async, (void *)(intptr_t)DASH_TOOL_MUSIC);
}

static void focus_clicked(lv_event_t *e)
{
    (void)e;
    if (!cc.panel) return;
    touched();
    show_list(true);
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    if (!cc.panel) return;
    touched();
    show_list(false);
}

static void row_clicked(lv_event_t *e)
{
    if (!cc.panel) return;
    touched();
    pick_row((int)(intptr_t)lv_event_get_user_data(e));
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
    if (!cc.idle_held && lv_tick_elaps(cc.last_input) >= IDLE_MS && !cc.dragging) {
        dash_cc_ui_close(true);
        return;
    }
    sync_labels(); /* the accent on a name fades back; the song moves on */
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

/* The images of a panel sliding away now show these descriptors, so a panel opened
 * meanwhile can reuse cc.bar and friends. */
#define PIX_COUNT (BARS + 1 + ROWS)
typedef struct {
    dash_pix_t pix[PIX_COUNT];
} closing_t;

static dash_pix_t *pix_slot(int i)
{
    return i < BARS ? &cc.bar[i] : i == BARS ? &cc.focus_icon : &cc.rows[i - BARS - 1].icon;
}

/* Runs after closed_anim_done, or when the screen goes first (language rebuild): the
 * images are gone either way, so their pixels can go too. */
static void closed_anim_deleted(lv_anim_t *a)
{
    closing_t *closing = (closing_t *)lv_anim_get_user_data(a);
    for (int i = 0; i < PIX_COUNT; ++i) dash_pix_free(closing->pix[i].px);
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

static void build_main(lv_obj_t *p)
{
    const lv_font_t *body = body_font();
    static const dash_str_t names[BARS] = {S_CC_BRIGHTNESS, S_CC_VOLUME};

    /* Now Playing: song names need zh16 (all of GB2312) in either language. */
    lv_obj_t *m = cc.music_box = button(p, COL_X0, MUSIC_Y, COL_X1 + COL_W - COL_X0, MUSIC_H, music_clicked, NULL);
    lv_obj_t *note = rect(m, 8, 8, 36, 36, T_LINE, 8);
    lv_obj_t *glyph_label = text(note, 0, 8, 36, &lv_font_montserrat_20, T_ACCENT, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(glyph_label, LV_SYMBOL_AUDIO);
    cc.music_title = text(m, 52, 6, 96, &dash_font_zh16, T_TEXT, LV_TEXT_ALIGN_LEFT);
    cc.music_artist = text(m, 52, 27, 96, &dash_font_zh16, T_MUTED, LV_TEXT_ALIGN_LEFT);
    cc.music_state = text(m, 136, 4, 44, &lv_font_montserrat_16, T_MUTED, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_height(cc.music_state, 44);
    lv_obj_set_style_pad_top(cc.music_state, 12, 0);
    lv_obj_set_style_radius(cc.music_state, 14, 0);
    lv_obj_set_style_bg_color(cc.music_state, lv_color_hex(T_LINE), 0);
    lv_obj_set_style_bg_opa(cc.music_state, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(cc.music_state, music_state_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_set_clickable(cc.music_state, false); /* only for the speaker's record */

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
        cc.name[i] = text(p, bar_x[i] - 10, NAME_Y, BAR_W + 20, body, T_MUTED, LV_TEXT_ALIGN_CENTER);
        lv_label_set_text(cc.name[i], dash_tr(names[i]));
    }

    int label_y = (TILE_H - lv_font_get_line_height(body)) / 2;
    lv_obj_t *f = cc.focus_tile = button(p, COL_X0, TILE_Y, COL_W, TILE_H, focus_clicked, NULL);
    cc.focus_icon_key = UINT32_MAX;
    glyph(&cc.focus_icon, f, 8, (TILE_H - GLYPH * CELL) / 2);
    cc.focus_text = text(f, 30, label_y, COL_W - 34, body, T_TEXT, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *t = cc.mute_tile = button(p, COL_X1, TILE_Y, COL_W, TILE_H, mute_clicked, NULL);
    lv_obj_add_event_cb(t, panel_pressed, LV_EVENT_PRESSED, NULL);
    cc.mute_icon = text(t, 6, (TILE_H - lv_font_get_line_height(&lv_font_montserrat_16)) / 2, 22,
                        &lv_font_montserrat_16, T_TEXT, LV_TEXT_ALIGN_CENTER);
    cc.mute_text = text(t, 30, label_y, COL_W - 34, body, T_TEXT, LV_TEXT_ALIGN_LEFT);
}

static void build_list(lv_obj_t *p)
{
    const lv_font_t *body = body_font(), *small = small_font();
    lv_obj_t *back = rect(p, 8, 6, 160, 38, 0, 8);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(back, lv_color_hex(T_LINE), LV_STATE_PRESSED);
    lv_obj_set_clickable(back, true);
    lv_obj_add_event_cb(back, back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *arrow = text(back, 6, 10, 18, &lv_font_montserrat_16, T_ACCENT, LV_TEXT_ALIGN_LEFT);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    lv_obj_t *title = text(back, 28, (38 - lv_font_get_line_height(body)) / 2, 128, body, T_TEXT, LV_TEXT_ALIGN_LEFT);
    lv_label_set_text(title, dash_tr(S_CC_FOCUS));

    static const dash_str_t titles[ROWS] = {S_CC_QUIET, S_CC_SLEEP, S_CC_SIGN, S_CC_CLOCK};
    static const dash_str_t subs[ROWS] = {S_CC_QUIET_SUB, S_CC_SLEEP_SUB_MANUAL, S_CC_SIGN_SUB, S_CC_CLOCK_SUB};
    for (int i = 0; i < ROWS; ++i) {
        focus_row_t *r = &cc.rows[i];
        bool link = i == ROW_SIGN || i == ROW_CLOCK;
        r->box = button(p, ROW_X, ROW_Y0 + i * (ROW_H + ROW_GAP), ROW_W, ROW_H, row_clicked, (void *)(intptr_t)i);
        if (glyph(&r->icon, r->box, 12, (ROW_H - GLYPH * CELL) / 2)) {
            const char (*art_rows)[10] = i == ROW_QUIET ? moon_art : i == ROW_SLEEP ? sleep_art
                                         : i == ROW_SIGN ? sign_art : clock_art;
            uint32_t col = i == ROW_SIGN ? T_BAD : i == ROW_CLOCK ? T_ACCENT : T_INFO;
            draw_glyph(&r->icon, art_rows, col);
        }
        r->title = text(r->box, 40, 7, ROW_W - 72, body, T_TEXT, LV_TEXT_ALIGN_LEFT);
        lv_label_set_text(r->title, dash_tr(titles[i]));
        r->sub = text(r->box, 40, 29, link ? ROW_W - 68 : ROW_W - 56, small, T_MUTED, LV_TEXT_ALIGN_LEFT);
        lv_label_set_text(r->sub, dash_tr(subs[i]));
        r->mark = text(r->box, ROW_W - 30, (ROW_H - lv_font_get_line_height(&lv_font_montserrat_16)) / 2, 22,
                       &lv_font_montserrat_16, link ? T_MUTED : T_INFO, LV_TEXT_ALIGN_CENTER);
        lv_label_set_text(r->mark, link ? LV_SYMBOL_RIGHT : "");
    }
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
    build_main(cc.main = layer(p));
    build_list(cc.list = layer(p));
    cc.list_shown = false;
    cc.row_focus = -1;
    lv_obj_set_hidden(cc.list, true);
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
    lv_async_call_cancel(sleep_async, NULL);
    lv_async_call_cancel(clock_async, NULL);
    lv_async_call_cancel(open_tool_async, (void *)(intptr_t)DASH_TOOL_SIGN);
    lv_async_call_cancel(open_tool_async, (void *)(intptr_t)DASH_TOOL_MUSIC);
    if (cc.list_shown) dash_menu_focus_clear();
    commit_pending();
    cc.dragging = cc.list_shown = false;
    for (int i = 0; i < PIX_COUNT; ++i) dash_pix_destroy(pix_slot(i));
    cc.clip = cc.panel = cc.main = cc.list = NULL;
    cc.music_box = cc.music_title = cc.music_artist = cc.music_state = NULL;
    cc.focus_tile = cc.focus_text = cc.mute_tile = cc.mute_icon = cc.mute_text = NULL;
    memset(cc.name, 0, sizeof(cc.name));
    for (int i = 0; i < ROWS; ++i) cc.rows[i].box = cc.rows[i].title = cc.rows[i].sub = cc.rows[i].mark = NULL;
}

void dash_cc_ui_close(bool anim)
{
    if (!cc.clip) return;
    lv_obj_t *clip = cc.clip, *panel = cc.panel;
    if (cc.list_shown) dash_menu_focus_clear(); /* before its card goes */
    closing_t *closing_px = anim && panel ? lv_malloc(sizeof(closing_t)) : NULL;
    if (closing_px) {
        /* The images keep showing while the panel slides away; the animation frees them. */
        for (int i = 0; i < PIX_COUNT; ++i) {
            dash_pix_t *slot = pix_slot(i);
            closing_px->pix[i] = *slot;
            if (slot->img) lv_image_set_src(slot->img, &closing_px->pix[i].dsc);
            memset(slot, 0, sizeof(*slot));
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

void dash_cc_ui_update(const dash_state_t *st, int64_t now)
{
    cc.link = st->ext_link;
    cc.music = st->music;
    cc.now = now;
    cc.clock_valid = st->clock_valid;
    if (cc.clock_valid && dash_focus_expire(&cc.focus, now) && cc.focus_cb) cc.focus_cb(&cc.focus);
    focus_report(false); /* the schedule may have started or ended sleep */
    sync_labels();
}

void dash_cc_ui_turn(int steps, bool brightness)
{
    if (!steps) return;
    touched();
    if (cc.list_shown) {
        if (brightness) return;
        cc.row_focus = ((cc.row_focus < 0 ? (steps > 0 ? -1 : 0) : cc.row_focus) + steps % ROWS + ROWS) % ROWS;
        dash_menu_focus_show(cc.rows[cc.row_focus].box);
        return;
    }
    int bar = brightness ? BAR_BRIGHT : BAR_VOLUME;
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

bool dash_cc_ui_click(void)
{
    if (!cc.panel || !cc.list_shown) return false;
    touched();
    if (cc.row_focus < 0) show_list(false); /* nothing picked: back to the levels */
    else pick_row(cc.row_focus);
    return true;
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

/* ------------------------------------------------------------------ focus API */

void dash_cc_ui_set_focus_hook(dash_cc_focus_hook_t hook)
{
    cc.focus_hook = hook;
}

void dash_cc_ui_set_focus_cb(dash_ui_focus_cb_t cb)
{
    cc.focus_cb = cb;
}

void dash_cc_ui_focus_restore(const dash_focus_state_t *f)
{
    if (f && dash_focus_valid(f)) cc.focus = *f;
    else dash_focus_init(&cc.focus);
    cc.focus_shown = DASH_FOCUS_OFF;
    focus_report(false);
}

const dash_focus_state_t *dash_cc_ui_focus_state(void)
{
    return &cc.focus;
}

dash_focus_t dash_cc_ui_focus(void)
{
    return dash_focus_effective(&cc.focus, cc.now, cc.clock_valid);
}

void dash_cc_ui_focus_choose(dash_focus_t mode)
{
    if (dash_focus_choose(&cc.focus, mode, cc.now, cc.clock_valid) && cc.focus_cb) cc.focus_cb(&cc.focus);
    focus_report(true);
}

bool dash_cc_ui_set_sleep_window(int from_min, int to_min)
{
    if (!dash_focus_set_window(&cc.focus, from_min, to_min)) return false;
    if (cc.focus_cb) cc.focus_cb(&cc.focus);
    focus_report(false);
    return true;
}
