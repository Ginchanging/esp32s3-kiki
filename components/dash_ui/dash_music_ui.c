#include "dash_music_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dash_cover.h"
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
#define THUMB 84 /* the cover sleeve on the stage */
#define THUMB_X 8
#define THUMB_Y 8
#define BIG 200 /* the full-screen cover, or the vinyl in its place */
#define BIG_X 20
#define BIG_Y 22
#define BIG_CELL 4
#define BIG_MS 200
#define FULL_BAR_W 200
/* Kiki's records: the list (one card per song) and the speaker's transport buttons. */
#define LIST_Y 34
#define LIST_H 242
#define ROW_H 44
#define ROW_DY 47
#define CTRL_Y 228
#define CTRL_W 64
#define CTRL_H 44

static dash_ui_player_cb_t player_cb; /* outlives the tool and language rebuilds */

/* The last cover the fetch task delivered. It outlives the tool (and language rebuilds), so a
 * song from the same album, which has the same id, shows it again without a download. */
static struct {
    char id[DASH_COVER_ID_LEN + 1];
    uint16_t *px; /* DASH_COVER_W x DASH_COVER_H RGB565 */
    void (*release)(void *);
    lv_image_dsc_t dsc;
    uint32_t top, bottom; /* full-screen backdrop */
    uint32_t gen;         /* bumped on every change */
    bool demo;            /* labelled demo: shown for any song */
} cover;

static struct {
    lv_obj_t *scr, *idle, *track, *title, *artist, *source, *status, *time, *bar, *fill;
    lv_obj_t *head, *pill, *ctrl[3], *list, *note;
    lv_obj_t *rows[DASH_PLAYER_TRACKS], *row_title[DASH_PLAYER_TRACKS], *row_sub[DASH_PLAYER_TRACKS];
    int row_count, sel;
    int8_t row_hot[DASH_PLAYER_TRACKS]; /* -1 unknown, 0 plain, 1 the current song */
    const dash_player_t *pl;            /* the caller's copy of the state (lives as long as the UI) */
    bool want_list, list_on, kiki;
    dash_pix_t stage;
    lv_timer_t *timer;
    uint32_t frame;
    bool playing, drawn, sleeve;
    int fill_w;
    uint32_t *thumb; /* THUMB x THUMB ARGB, made from cover generation thumb_gen */
    uint32_t thumb_gen;
    dash_music_t last;
    int64_t last_now;
    bool have_last;
    /* full screen */
    lv_obj_t *full, *f_title, *f_artist, *f_mid, *f_at, *f_left, *f_bar, *f_fill;
    dash_pix_t big;
    lv_timer_t *big_timer;
    uint32_t big_frame;
    bool full_cover;
    int f_fill_w;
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

static bool has_cover(const dash_music_t *m)
{
    if (!cover.px || !m->title[0]) return false;
    return cover.demo || (m->cover[0] && !strcmp(cover.id, m->cover));
}

static const char *source_name(const dash_music_t *m)
{
    return m->src == DASH_MUSIC_SRC_MAC      ? "Mac"
           : m->src == DASH_MUSIC_SRC_IPHONE ? "iPhone"
           : m->src == DASH_MUSIC_SRC_KIKI   ? dash_tr(S_MUSIC_SRC_KIKI)
                                             : dash_tr(S_MUSIC_SRC_OTHER);
}

static void cell_at(dash_pix_t *p, int cell, int cx, int cy, uint32_t argb)
{
    dash_pix_rect(p, cx * cell, cy * cell, cell, cell, argb);
}

/* A record in cells: grooves, a streak of light that turns with spin, the label. hole = ARGB. */
static void draw_disc(dash_pix_t *p, int cell, int ox, int oy, int r, uint32_t spin, uint32_t hole)
{
    const float turn = (float)(spin % 12) * (6.2831853f / 12.0f);
    for (int y = -r; y <= r; ++y) {
        for (int x = -r; x <= r; ++x) {
            int d2 = x * x + y * y;
            if (d2 > r * r) continue;
            uint32_t c = 0x1F1C27;
            if (d2 <= 3 * 3) c = d2 <= 1 ? 0 : 0xFF6B6B; /* label and hole */
            else if (d2 <= 6 * 6) c = d2 <= 5 * 5 ? 0xFF8A75 : 0x1F1C27;
            else if ((int)sqrtf((float)d2) % 3 == 0) c = 0x2B2734; /* grooves */
            if (d2 > 6 * 6) {
                float a = atan2f((float)y, (float)x) - turn;
                while (a < 0) a += 6.2831853f;
                if (a < 0.30f && c != 0x1F1C27) c = 0x5A5470; /* light on the grooves */
            }
            if (d2 > (r - 1) * (r - 1)) c = 0x0C0B12; /* rim */
            cell_at(p, cell, ox + x, oy + y, c ? dash_argb(c) : hole);
        }
    }
}

/* Tone arm: a round pivot at (px, py), a two-cell arm, the head on the outer grooves. */
static void draw_arm(dash_pix_t *p, int cell, int px, int py)
{
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            int d2 = x * x + y * y;
            if (d2 <= 5) cell_at(p, cell, px + x, py + y, dash_argb(d2 <= 1 ? 0x6E6880 : 0xD9D4E6));
        }
    }
    for (int i = 0; i < 10; ++i) {
        cell_at(p, cell, px - 1 - i / 2, py + 2 + i, dash_argb(0xA8A3B8));
        cell_at(p, cell, px - i / 2, py + 2 + i, dash_argb(0xA8A3B8));
    }
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) cell_at(p, cell, px - 7 + x, py + 12 + y, dash_argb(0xD9D4E6));
    }
}

/* Four corner brackets: tap for full screen. */
static void draw_expand_hint(dash_pix_t *p, int x, int y)
{
    const uint32_t c = dash_argb(T_MUTED);
    const int s = 10, t = 2, a = 4;
    dash_pix_rect(p, x, y, a, t, c);
    dash_pix_rect(p, x, y, t, a, c);
    dash_pix_rect(p, x + s - a, y, a, t, c);
    dash_pix_rect(p, x + s - t, y, t, a, c);
    dash_pix_rect(p, x, y + s - t, a, t, c);
    dash_pix_rect(p, x, y + s - a, t, a, c);
    dash_pix_rect(p, x + s - a, y + s - t, a, t, c);
    dash_pix_rect(p, x + s - t, y + s - a, t, a, c);
}

/* A record turning under its arm (or peeking out of the cover's sleeve), and a little spectrum. */
static void draw_stage(void)
{
    if (!mu.stage.px) return;
    dash_pix_clear(&mu.stage, dash_argb(T_CARD));
    if (mu.sleeve && mu.thumb) {
        draw_disc(&mu.stage, CELL, 43, 25, 17, mu.frame, dash_argb(T_CARD));
        dash_pix_rect(&mu.stage, THUMB_X + 2, THUMB_Y + 2, THUMB, THUMB, dash_argb(T_SHADOW)); /* pixel shadow */
        dash_pix_rect(&mu.stage, THUMB_X - 1, THUMB_Y - 1, THUMB + 2, THUMB + 2, dash_argb(T_SHADOW));
        for (int y = 0; y < THUMB; ++y) {
            memcpy(&mu.stage.px[(THUMB_Y + y) * STAGE_W + THUMB_X], &mu.thumb[y * THUMB], THUMB * 4);
        }
    } else {
        draw_disc(&mu.stage, CELL, 27, 25, 22, mu.frame, dash_argb(T_CARD));
        draw_arm(&mu.stage, CELL, 55, 5);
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
            for (int j = 0; j < 4; ++j) cell_at(&mu.stage, CELL, 62 + i * 6 + j, 45 - k, dash_argb(ink[i]));
        }
    }
    draw_expand_hint(&mu.stage, STAGE_W - 14, 5);
    dash_pix_commit(&mu.stage);
    mu.drawn = true;
}

static void tick(lv_timer_t *t)
{
    (void)t;
    ++mu.frame;
    draw_stage();
}

static void draw_big(void)
{
    if (!mu.big.px) return;
    dash_pix_clear(&mu.big, 0);
    draw_disc(&mu.big, BIG_CELL, 21, 27, 19, mu.big_frame, 0);
    draw_arm(&mu.big, BIG_CELL, 46, 9);
    dash_pix_commit(&mu.big);
}

static void big_tick(lv_timer_t *t)
{
    (void)t;
    ++mu.big_frame;
    draw_big();
}

static void fmt_time(char *buf, size_t n, unsigned s)
{
    snprintf(buf, n, "%u:%02u", s / 60, s % 60);
}

static void collapse(void)
{
    if (!mu.full) return;
    if (mu.big_timer) lv_timer_delete(mu.big_timer);
    mu.big_timer = NULL;
    lv_obj_delete(mu.full); /* images first, then the buffers they show */
    dash_pix_destroy(&mu.big);
    mu.full = mu.f_title = mu.f_artist = mu.f_mid = mu.f_at = mu.f_left = mu.f_bar = mu.f_fill = NULL;
    mu.drawn = false; /* the stage was frozen underneath */
}

static void refresh(void)
{
    if (mu.have_last) dash_music_ui_update(&mu.last, mu.pl, mu.last_now);
}

void dash_ui_set_player_cb(dash_ui_player_cb_t cb)
{
    player_cb = cb;
}

void dash_music_ui_player(dash_player_action_t action, int track)
{
    if (player_cb) player_cb(action, track);
}

/* A song in the list: start it, or pause / resume it if it is the one in hand. */
static void choose(int i)
{
    if (!mu.pl || i < 0 || i >= mu.pl->count || mu.pl->link != DASH_PLAYER_READY) return;
    if (i == dash_player_shown(mu.pl) && dash_player_engaged(mu.pl)) dash_music_ui_player(DASH_PLAYER_TOGGLE, i);
    else dash_music_ui_player(DASH_PLAYER_PLAY, i);
    mu.want_list = false; /* back to the record turning */
    mu.sel = -1;
    dash_menu_focus_clear();
}

static void row_clicked(lv_event_t *e)
{
    choose((int)(intptr_t)lv_event_get_user_data(e));
    refresh();
}

static void ctrl_clicked(lv_event_t *e)
{
    static const dash_player_action_t act[3] = {DASH_PLAYER_PREV, DASH_PLAYER_TOGGLE, DASH_PLAYER_NEXT};
    dash_music_ui_player(act[(int)(intptr_t)lv_event_get_user_data(e)], -1);
}

static void pill_clicked(lv_event_t *e)
{
    (void)e;
    mu.want_list = !mu.list_on;
    mu.sel = -1;
    dash_menu_focus_clear();
    refresh();
}

static void full_clicked(lv_event_t *e)
{
    (void)e;
    collapse();
    refresh();
}

/* Full screen on the screen itself (like the status sign), so popups still show above it. */
static void expand(void)
{
    if (mu.full || !mu.scr || !mu.have_last) return;
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    const lv_font_t *small = zh ? &dash_font_zh12 : &lv_font_montserrat_12;
    mu.full_cover = has_cover(&mu.last);
    lv_obj_t *o = mu.full = rect(mu.scr, 0, 0, DASH_UI_W, DASH_UI_H, mu.full_cover ? cover.top : 0x2A2540, 0);
    lv_obj_set_style_bg_grad_color(o, lv_color_hex(mu.full_cover ? cover.bottom : T_SHADOW), 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
    lv_obj_set_clickable(o, true);
    lv_obj_set_gesture_bubble(o, false); /* a swipe closes it, it never turns the page */
    lv_obj_add_event_cb(o, full_clicked, LV_EVENT_CLICKED, NULL);
    if (mu.full_cover) {
        lv_obj_t *shade = rect(o, BIG_X + 3, BIG_Y + 4, BIG, BIG, 0x000000, T_RADIUS);
        lv_obj_set_style_bg_opa(shade, LV_OPA_40, 0);
        lv_obj_t *frame = rect(o, BIG_X, BIG_Y, BIG, BIG, T_CARD, T_RADIUS);
        lv_obj_set_style_clip_corner(frame, true, 0);
        lv_obj_t *img = lv_image_create(frame);
        lv_obj_set_clickable(img, false);
        lv_image_set_src(img, &cover.dsc);
        lv_obj_set_pos(img, 0, 0);
    } else if (dash_pix_create(&mu.big, o, BIG, BIG)) {
        lv_obj_set_clickable(mu.big.img, false);
        lv_obj_set_pos(mu.big.img, BIG_X, BIG_Y);
        draw_big();
    }
    mu.f_title = text(o, BIG_X, 232, BIG, 1, &dash_font_zh16, T_TEXT, LV_TEXT_ALIGN_LEFT);
    lv_label_set_long_mode(mu.f_title, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR); /* moves only when too long */
    mu.f_artist = text(o, BIG_X, 254, BIG, 1, &dash_font_zh16, T_TEXT, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_style_text_opa(mu.f_artist, LV_OPA_70, 0);
    mu.f_bar = rect(o, BIG_X, 284, FULL_BAR_W, 4, 0xFFFFFF, 2);
    lv_obj_set_style_bg_opa(mu.f_bar, LV_OPA_30, 0);
    mu.f_fill = rect(mu.f_bar, 0, 0, 0, 4, T_TEXT, 2);
    mu.f_fill_w = 0;
    mu.f_at = text(o, BIG_X, 293, 70, 1, small, T_TEXT, LV_TEXT_ALIGN_LEFT);
    mu.f_mid = text(o, BIG_X + 60, 293, 80, 1, small, T_TEXT, LV_TEXT_ALIGN_CENTER);
    mu.f_left = text(o, BIG_X + BIG - 70, 293, 70, 1, small, T_TEXT, LV_TEXT_ALIGN_RIGHT);
    lv_obj_set_style_text_opa(mu.f_at, LV_OPA_70, 0);
    lv_obj_set_style_text_opa(mu.f_mid, LV_OPA_70, 0);
    lv_obj_set_style_text_opa(mu.f_left, LV_OPA_70, 0);
}

static void stage_clicked(lv_event_t *e)
{
    (void)e;
    if (!mu.have_last || !dash_music_showable(&mu.last, mu.last_now)) return;
    expand();
    refresh();
}

void dash_music_ui_create(lv_obj_t *pane)
{
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    const lv_font_t *small = zh ? &dash_font_zh12 : &lv_font_montserrat_12;
    mu.scr = lv_obj_get_screen(pane);
    /* Records / Now: switches between the song and the list. A word in Chinese, an icon in
     * English, where the title needs the room. */
    const int pill_w = zh ? 66 : 44, pill_x = 230 - pill_w;
    lv_obj_t *t = mu.head = text(pane, DASH_TOOL_TITLE_X, 3, pill_x - 4 - DASH_TOOL_TITLE_X, 1,
                                 zh ? &dash_font_zh20 : &lv_font_montserrat_20, T_TEXT, LV_TEXT_ALIGN_LEFT);
    lv_label_set_text(t, dash_tr(S_MUSIC_TITLE));
    lv_obj_t *pill = mu.pill = text(pane, pill_x, 4, pill_w, 1, zh ? &dash_font_zh16 : &lv_font_montserrat_16,
                                    T_TEXT, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_height(pill, 26);
    lv_obj_set_style_pad_top(pill, zh ? 2 : 4, 0);
    lv_obj_set_style_bg_color(pill, lv_color_hex(T_LINE), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pill, 13, 0);
    lv_obj_set_clickable(pill, true);
    lv_obj_set_ext_click_area(pill, 10);
    lv_obj_add_event_cb(pill, pill_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_set_hidden(pill, true);
    mu.list = rect(pane, 0, LIST_Y, DASH_UI_W, LIST_H, T_BG, 0);
    lv_obj_set_hidden(mu.list, true);
    mu.note = text(pane, 10, LIST_Y + LIST_H - 20, 220, 1, &dash_font_zh16, T_MUTED, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_hidden(mu.note, true);
    mu.sel = -1;
    mu.idle = text(pane, 10, 110, 220, 3, zh ? &dash_font_zh16 : &lv_font_montserrat_16, T_MUTED,
                   LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(mu.idle, dash_tr(S_MUSIC_IDLE));
    mu.track = rect(pane, 0, 34, DASH_UI_W, 242, T_BG, 0);
    lv_obj_set_hidden(mu.track, true);
    rect(mu.track, 12, 4, STAGE_W, STAGE_H, T_SHADOW, T_RADIUS);
    lv_obj_t *stage_card = rect(mu.track, 10, 2, STAGE_W, STAGE_H, T_CARD, T_RADIUS);
    lv_obj_set_style_clip_corner(stage_card, true, 0);
    /* The whole upper half opens the full-screen player. */
    lv_obj_set_clickable(stage_card, true);
    lv_obj_set_ext_click_area(stage_card, 8);
    lv_obj_add_event_cb(stage_card, stage_clicked, LV_EVENT_CLICKED, NULL);
    if (dash_pix_create(&mu.stage, stage_card, STAGE_W, STAGE_H)) {
        lv_obj_set_clickable(mu.stage.img, false);
        lv_obj_set_pos(mu.stage.img, 0, 0);
    }

    rect(mu.track, 12, 114, 220, 126, T_SHADOW, T_RADIUS);
    lv_obj_t *card = rect(mu.track, 10, 112, 220, 126, T_CARD, T_RADIUS);
    mu.title = text(card, 10, 8, 200, 2, &dash_font_zh16, T_TEXT, LV_TEXT_ALIGN_LEFT);
    mu.artist = text(card, 10, 50, 200, 1, &dash_font_zh16, T_MUTED, LV_TEXT_ALIGN_LEFT);
    mu.source = text(card, 10, 75, 100, 1, small, T_INFO, LV_TEXT_ALIGN_LEFT);
    mu.status = text(card, 110, 75, 100, 1, small, T_TEXT, LV_TEXT_ALIGN_RIGHT);
    mu.bar = rect(card, 10, 94, BAR_W, 8, T_LINE, 3);
    mu.fill = rect(mu.bar, 0, 0, 0, 8, 0xC2A7FA, 3);
    mu.time = text(card, 10, 105, 200, 1, small, T_MUTED, LV_TEXT_ALIGN_RIGHT);
    static const char *const glyph[3] = {LV_SYMBOL_PREV, LV_SYMBOL_PLAY, LV_SYMBOL_NEXT};
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *b = mu.ctrl[i] = text(pane, 16 + i * (CTRL_W + 8), CTRL_Y, CTRL_W, 1, &lv_font_montserrat_20,
                                        T_TEXT, LV_TEXT_ALIGN_CENTER);
        lv_obj_set_height(b, CTRL_H);
        lv_obj_set_style_pad_top(b, (CTRL_H - lv_font_get_line_height(&lv_font_montserrat_20)) / 2, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(T_LINE), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(b, 8, 0);
        lv_label_set_text(b, glyph[i]);
        lv_obj_set_clickable(b, true);
        lv_obj_add_event_cb(b, ctrl_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_set_hidden(b, true);
    }
    dash_music_ui_player(DASH_PLAYER_REFRESH, -1); /* the list may have changed on the hub */
}

/* The info card: the Mac's song keeps its two-line title; the speaker's song makes room for
 * the transport buttons. */
static void layout(bool kiki)
{
    const int line = lv_font_get_line_height(&dash_font_zh16);
    lv_label_set_long_mode(mu.title, kiki ? LV_LABEL_LONG_MODE_DOTS : LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(mu.title, kiki ? line : 2 * line);
    lv_obj_set_y(mu.title, kiki ? 5 : 8);
    lv_obj_set_y(mu.artist, kiki ? 27 : 50);
    lv_obj_set_y(mu.bar, kiki ? 52 : 94);
    lv_obj_set_y(mu.source, kiki ? 63 : 75);
    lv_obj_set_y(mu.time, kiki ? 63 : 105);
    show(mu.status, !kiki);
    mu.kiki = kiki;
}

static void build_rows(int count)
{
    if (count == mu.row_count) return;
    dash_menu_focus_clear(); /* it may outline a card about to go */
    lv_obj_clean(mu.list);
    memset(mu.rows, 0, sizeof(mu.rows));
    for (int i = 0; i < count; ++i) {
        lv_obj_t *c = mu.rows[i] = rect(mu.list, 10, 2 + i * ROW_DY, 220, ROW_H, T_CARD, T_RADIUS);
        lv_obj_set_clickable(c, true);
        lv_obj_add_event_cb(c, row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        mu.row_title[i] = text(c, 10, 2, 200, 1, &dash_font_zh16, T_TEXT, LV_TEXT_ALIGN_LEFT);
        mu.row_sub[i] = text(c, 10, 23, 200, 1, &dash_font_zh16, T_MUTED, LV_TEXT_ALIGN_LEFT);
        mu.row_hot[i] = -1;
    }
    lv_obj_set_scroll_dir(mu.list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(mu.list, LV_SCROLLBAR_MODE_OFF);
    mu.row_count = count;
}

static void fmt_time(char *buf, size_t n, unsigned s);

static void update_list(const dash_player_t *p)
{
    build_rows(p->count);
    const int shown = dash_player_engaged(p) ? dash_player_shown(p) : -1;
    const dash_play_state_t state = dash_player_shown_state(p);
    for (int i = 0; i < p->count; ++i) {
        const dash_track_t *t = &p->tracks[i];
        char buf[DASH_MUSIC_ARTIST + 40], len[12];
        const char *artist = t->artist[0] ? t->artist : dash_tr(S_MUSIC_NO_ARTIST);
        set_value(mu.row_title[i], t->title);
        fmt_time(len, sizeof(len), t->duration_s);
        if (i == shown && state == DASH_PLAY_LOADING) {
            char what[32];
            if (p->requested >= 0) snprintf(what, sizeof(what), "%s", dash_tr(S_MUSIC_LOADING));
            else snprintf(what, sizeof(what), dash_tr(S_MUSIC_LOADING_FMT), p->loaded_pct);
            snprintf(buf, sizeof(buf), "%s · %s", what, artist);
        } else if (i == shown) {
            const char *mark = state == DASH_PLAY_PAUSED ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY;
            snprintf(buf, sizeof(buf), "%s %s · %s", mark, len, artist);
        } else {
            snprintf(buf, sizeof(buf), "%s · %s", len, artist);
        }
        set_value(mu.row_sub[i], buf);
        int8_t hot = i == shown;
        if (mu.row_hot[i] != hot) {
            mu.row_hot[i] = hot;
            lv_obj_set_style_text_color(mu.row_title[i], lv_color_hex(hot ? T_ACCENT : T_TEXT), 0);
            lv_obj_set_style_bg_color(mu.rows[i], lv_color_hex(hot ? 0x2F2A3D : T_CARD), 0);
        }
    }
}

static void ensure_thumb(void)
{
    if (!mu.thumb) mu.thumb = dash_pix_alloc(THUMB * THUMB * 4);
    if (mu.thumb && mu.thumb_gen != cover.gen) {
        dash_cover_scale(cover.px, mu.thumb, THUMB);
        mu.thumb_gen = cover.gen;
        mu.drawn = false;
    }
}

static void update_full(const dash_music_t *m, bool active, uint16_t at)
{
    set_value(mu.f_title, m->title);
    set_value(mu.f_artist, m->artist[0] ? m->artist : dash_tr(S_MUSIC_NO_ARTIST));
    set_value(mu.f_mid, active ? source_name(m) : dash_tr(S_MUSIC_PAUSED));
    char a[16], b[16];
    if (m->duration_s) {
        fmt_time(a, sizeof(a), at);
        b[0] = '-';
        fmt_time(b + 1, sizeof(b) - 1, at < m->duration_s ? (unsigned)(m->duration_s - at) : 0u);
    } else {
        if (at) fmt_time(a, sizeof(a), at);
        else snprintf(a, sizeof(a), "--:--");
        b[0] = '\0';
    }
    set_value(mu.f_at, a);
    set_value(mu.f_left, b);
    show(mu.f_bar, m->duration_s != 0);
    int w = m->duration_s ? (int)((uint32_t)at * FULL_BAR_W / m->duration_s) : 0;
    if (w != mu.f_fill_w) {
        mu.f_fill_w = w;
        lv_obj_set_width(mu.f_fill, w);
    }
    bool spin = active && mu.big.px;
    if (spin && !mu.big_timer) mu.big_timer = lv_timer_create(big_tick, BIG_MS, NULL);
    if (!spin && mu.big_timer) {
        lv_timer_delete(mu.big_timer);
        mu.big_timer = NULL;
    }
}

void dash_music_ui_update(const dash_music_t *m, const dash_player_t *p, int64_t now)
{
    if (!mu.title) return;
    if (m != &mu.last) mu.last = *m;
    if (p) mu.pl = p;
    mu.last_now = now;
    mu.have_last = true;
    uint16_t at = 0;
    bool active = dash_music_active(m, now, &at);
    bool showable = active || dash_music_showable(m, now);
    if (!active) at = m->elapsed_s;
    /* With nothing to show, the list is the page; otherwise the pill switches. */
    const bool list_on = mu.pl && (mu.want_list || !showable);
    if (list_on != mu.list_on) {
        mu.list_on = list_on;
        mu.sel = -1;
        dash_menu_focus_clear();
        if (list_on && mu.full) collapse();
    }
    set_value(mu.head, dash_tr(list_on ? S_MUSIC_RECORDS : S_MUSIC_TITLE));
    show(mu.pill, mu.pl && showable);
    if (dash_i18n_get() == DASH_LANG_ZH) set_value(mu.pill, dash_tr(list_on ? S_MUSIC_NOW_BTN : S_MUSIC_RECORDS_BTN));
    else set_value(mu.pill, list_on ? LV_SYMBOL_AUDIO : LV_SYMBOL_LIST);
    const int count = mu.pl ? mu.pl->count : 0;
    show(mu.list, list_on && count > 0);
    const bool list_controls = list_on && count > 0 && mu.pl->link == DASH_PLAYER_READY;
    const char *note = "";
    if (list_on && count > 0 && mu.pl->link == DASH_PLAYER_NO_SPEAKER) note = dash_tr(S_MUSIC_NO_SPEAKER);
    else if (list_on && count > 0 && mu.pl->link == DASH_PLAYER_OLD_SPEAKER) note = dash_tr(S_MUSIC_OLD_SPEAKER);
    else if (list_on && count > 0 && mu.pl->load_failed) note = dash_tr(S_MUSIC_LOAD_FAILED);
    set_value(mu.note, note);
    show(mu.note, note[0] != '\0');
    if (list_on && count > 0) {
        const int height = (list_controls ? CTRL_Y - LIST_Y - 4 : LIST_H) - (note[0] ? 22 : 0);
        lv_obj_set_height(mu.list, height);
        lv_obj_set_y(mu.note, LIST_Y + height + 1);
        lv_obj_set_scrollable(mu.list, 2 + (count - 1) * ROW_DY + ROW_H > height);
        update_list(mu.pl);
    }
    if (list_on && !count) {
        set_value(mu.idle, dash_tr(!mu.pl->lib_ok ? (mu.pl->lib_failed ? S_MUSIC_LIB_FAIL : S_MUSIC_LIB_WAIT)
                                                  : S_MUSIC_LIB_EMPTY));
    } else if (!showable) {
        set_value(mu.idle, dash_tr(S_MUSIC_IDLE));
    }
    const bool kiki = m->src == DASH_MUSIC_SRC_KIKI;
    if (kiki != mu.kiki) layout(kiki);
    for (int i = 0; i < 3; ++i) show(mu.ctrl[i], list_controls || (kiki && showable && !list_on));
    set_value(mu.ctrl[1], kiki && active ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    if (mu.full && (!showable || has_cover(m) != mu.full_cover)) {
        collapse(); /* stopped, or the cover arrived (or went): rebuild with the other picture */
        if (showable) expand();
    }
    if (mu.full) update_full(m, active, at);

    show(mu.idle, list_on ? !count : !showable);
    show(mu.track, showable && !list_on);
    if (showable) {
        set_value(mu.title, m->title);
        set_value(mu.artist, m->artist[0] ? m->artist : dash_tr(S_MUSIC_NO_ARTIST));
        char loading[32];
        if (kiki && mu.pl && dash_player_shown_state(mu.pl) == DASH_PLAY_LOADING) {
            if (mu.pl->requested >= 0) snprintf(loading, sizeof(loading), "%s", dash_tr(S_MUSIC_LOADING));
            else snprintf(loading, sizeof(loading), dash_tr(S_MUSIC_LOADING_FMT), mu.pl->loaded_pct);
            set_value(mu.source, loading);
        } else {
            set_value(mu.source, source_name(m));
        }
        set_value(mu.status, dash_tr(active ? S_MUSIC_PLAYING : S_MUSIC_PAUSED));
        char buf[40], a[12], b[12];
        if (m->duration_s) {
            fmt_time(a, sizeof(a), at);
            fmt_time(b, sizeof(b), m->duration_s);
            snprintf(buf, sizeof(buf), "%s / %s", a, b);
        } else if (at) {
            fmt_time(buf, sizeof(buf), at);
        } else {
            snprintf(buf, sizeof(buf), "--:--");
        }
        set_value(mu.time, buf);
        show(mu.bar, m->duration_s != 0);
        int w = m->duration_s ? (int)((uint32_t)at * BAR_W / m->duration_s) : 0;
        if (w != mu.fill_w) {
            mu.fill_w = w;
            lv_obj_set_width(mu.fill, w);
        }
    }
    bool sleeve = has_cover(m);
    if (sleeve) ensure_thumb();
    if (sleeve != mu.sleeve) {
        mu.sleeve = sleeve;
        mu.drawn = false;
    }
    if (active != mu.playing) {
        mu.playing = active;
        mu.drawn = false;
    }
    /* The stage under the full screen stays frozen: redrawing it would only resend hidden pixels. */
    bool animate = active && !mu.full && !list_on;
    if (animate && !mu.timer) mu.timer = lv_timer_create(tick, FRAME_MS, NULL);
    if (!animate && mu.timer) {
        lv_timer_delete(mu.timer);
        mu.timer = NULL;
    }
    if (showable && !list_on && !mu.drawn && !mu.full) draw_stage(); /* paused: one still frame */
}

bool dash_music_ui_click(void)
{
    if (mu.full) {
        collapse();
        refresh();
        return true;
    }
    if (!mu.title) return false;
    if (mu.list_on) {
        if (mu.pl && mu.pl->count) {
            int shown = dash_player_shown(mu.pl);
            choose(mu.sel >= 0 ? mu.sel : shown >= 0 ? shown : 0);
            refresh();
        }
        return true;
    }
    if (!mu.have_last || !dash_music_showable(&mu.last, mu.last_now)) return false;
    if (mu.last.src == DASH_MUSIC_SRC_KIKI) { /* the speaker's song: play / pause */
        dash_music_ui_player(DASH_PLAYER_TOGGLE, -1);
        return true;
    }
    expand();
    refresh();
    return true;
}

bool dash_music_ui_turn(int steps)
{
    if (!mu.title || !mu.pl || !steps) return false;
    if (mu.list_on) {
        if (!mu.pl->count) return true;
        int base = mu.sel >= 0 ? mu.sel : dash_player_shown(mu.pl);
        mu.sel = dash_player_step(mu.pl, base, steps); /* from nothing: the first or the last song */
        if (mu.sel >= 0 && mu.sel < mu.row_count && mu.rows[mu.sel]) {
            dash_menu_focus_show(mu.rows[mu.sel]);
            lv_obj_scroll_to_view(mu.rows[mu.sel], LV_ANIM_ON);
        }
        return true;
    }
    if (mu.have_last && mu.last.src == DASH_MUSIC_SRC_KIKI) {
        dash_music_ui_player(steps > 0 ? DASH_PLAYER_NEXT : DASH_PLAYER_PREV, -1);
        return true;
    }
    return false;
}

bool dash_music_ui_expanded(void)
{
    return mu.full != NULL;
}

void dash_music_ui_set_cover(const char *id, uint16_t *px, void (*release)(void *), bool demo)
{
    uint16_t *old = cover.px;
    void (*old_release)(void *) = cover.release;
    bool was_full = mu.full != NULL;
    collapse(); /* no image may still show the old buffer once it is released */
    uint32_t gen = cover.gen + 1;
    memset(&cover, 0, sizeof(cover));
    cover.gen = gen;
    if (px) {
        snprintf(cover.id, sizeof(cover.id), "%s", id ? id : "");
        cover.px = px;
        cover.release = release;
        cover.demo = demo;
        cover.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        cover.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        cover.dsc.header.w = DASH_COVER_W;
        cover.dsc.header.h = DASH_COVER_H;
        cover.dsc.header.stride = DASH_COVER_W * 2;
        cover.dsc.data_size = DASH_COVER_BYTES;
        cover.dsc.data = (const uint8_t *)px;
        dash_cover_tint(px, &cover.top, &cover.bottom);
    }
    if (old && old != px && old_release) old_release(old);
    if (was_full) expand();
    refresh();
}

void dash_music_ui_demo_cover(bool on)
{
    if (!on) {
        if (cover.demo) dash_music_ui_set_cover(NULL, NULL, NULL, false);
        return;
    }
    uint16_t *px = dash_pix_alloc(DASH_COVER_BYTES);
    if (!px) return;
    dash_cover_demo(px);
    dash_music_ui_set_cover("demo", px, dash_pix_free, true);
}

void dash_music_ui_destroy(void)
{
    if (mu.list_on) dash_menu_focus_clear(); /* it may outline a song card */
    collapse(); /* the full screen hangs on the screen, not in the pane */
    if (mu.timer) lv_timer_delete(mu.timer);
    dash_pix_destroy(&mu.stage);
    dash_pix_free(mu.thumb);
    memset(&mu, 0, sizeof(mu));
}
