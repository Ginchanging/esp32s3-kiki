#include "dash_arcade_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dash_cat.h"
#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_theme.h"
#include "dash_tools_ui.h"
#include "sprites/dash_sprites.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh16)
LV_FONT_DECLARE(dash_font_zh20)

#define FRAME_MS 33
#define WHEEL_FRAME_MS 40
#define FIELD_X 10
#define FIELD_Y 52
#define KIKI 64              /* Kiki at 2x */
#define WHEEL_PX 150
#define WHEEL_CELL 2
#define WHEEL_CELLS (WHEEL_PX / WHEEL_CELL)
#define WHEEL_R 36           /* cells */
#define OPTION_MAX 24
#define LOOK_HOLD_MS 450

typedef enum { VIEW_MENU, VIEW_FISH, VIEW_WHEEL } view_t;
typedef enum { SET_FOOD, SET_BREAK, SET_LUCK, SET_CUSTOM, SET_COUNT } wheel_set_t;

typedef struct { const char *en, *zh; } pair_t;

static const pair_t food[] = {
    {"Pork rice", "猪脚饭"}, {"Malatang", "麻辣烫"}, {"Ramen", "拉面"}, {"Braised chicken", "黄焖鸡"},
    {"Claypot rice", "煲仔饭"}, {"Dumplings", "饺子"}, {"Salad", "轻食沙拉"}, {"Canteen", "饭堂随缘"},
};
static const pair_t pause[] = {
    {"Drink water", "喝杯水"}, {"Stretch", "拉伸一下"}, {"Take a walk", "走一走"},
    {"Look far away", "远眺放空"}, {"One song", "听首歌"}, {"Wash your face", "洗把脸"},
};
static const pair_t luck[] = {
    {"Great luck", "大吉"}, {"Good luck", "中吉"}, {"Some luck", "小吉"},
    {"Luck", "吉"}, {"Late luck", "末吉"}, {"Draw again", "再抽一次"},
};

static const uint32_t sector_ink[DASH_WHEEL_MAX] = {
    0xFF8A75, 0xFFD166, 0x7BD389, 0x6EC6FF, 0xB48CFF, 0xFF9EAA, 0xF7B267, 0x8FB8FF,
};

/* 8x8 falling items: dried fish, golden fish, and the spoiled fish skeleton to dodge. */
static const char items[3][8][9] = {
    [DASH_FISH_NORMAL] = {"........", "........", ".ssss..s", "sSkSsss.", "sSSSsss.", ".ssss..s",
                          "........", "........"},
    [DASH_FISH_GOLD] = {"........", "........", ".yyyy..y", "ywkwyyy.", "ywwyyyy.", ".yyyy..y",
                        "........", "........"},
    [DASH_FISH_BONE] = {"........", "........", "GG.g.g.G", "GkGGGGG.", "GG.g.g.G", "........",
                        "........", "........"},
};
static const char heart[6][8] = {".rr.rr.", "rrrrrrr", "rrrrrrr", ".rrrrr.", "..rrr..", "...r..."};
static const uint32_t palette[128] = {
    ['s'] = 0xA8A3B8, ['S'] = 0xD9D4E6, ['k'] = 0x3B2A2E, ['y'] = 0xFFD166, ['w'] = 0xFFF6D8,
    ['G'] = 0xC8E6B0, ['g'] = 0x8FB07A, ['r'] = 0xFF6B6B, ['m'] = 0x4A4658,
};

static struct {
    /* kept while the tool is closed */
    uint32_t best;
    bool muted;
    int menu_focus;
    wheel_set_t set;
    uint32_t seed;
    char custom[DASH_WHEEL_MAX][OPTION_MAX];
    int custom_n;
    dash_ui_sfx_cb_t sfx_cb;
    dash_ui_arcade_save_cb_t save_cb;
    /* objects */
    lv_obj_t *pane, *view, *title, *mute_label;
    view_t current;
    lv_timer_t *timer;
    uint32_t last_tick;
    /* menu */
    lv_obj_t *cards[2];
    dash_pix_t menu_kiki, menu_wheel;
    /* fish */
    dash_fish_t game;
    lv_obj_t *field, *banner, *banner_text;
    dash_pix_t hud, sky, kiki, item_pix[DASH_FISH_MAX];
    int item_kind[DASH_FISH_MAX];
    int look, hold_look;
    uint32_t look_until, over_at;
    uint32_t hud_score, hud_best;
    int hud_lives;
    /* wheel */
    dash_wheel_t wheel;
    dash_pix_t disc, pointer;
    uint8_t *angles; /* per wheel cell: clockwise angle from the top, 0..255 */
    lv_obj_t *result, *theme;
    uint32_t bump_until;
    float drawn_angle;
} ar = {.set = SET_FOOD, .seed = 0x5EEDu};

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

static lv_obj_t *text(lv_obj_t *p, int x, int y, int w, int lines, const lv_font_t *font, uint32_t ink,
                      lv_text_align_t align, const char *s)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lines * lv_font_get_line_height(font));
    lv_label_set_long_mode(l, lines > 1 ? LV_LABEL_LONG_MODE_WRAP : LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(ink), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_text(l, s);
    return l;
}

static void set_value(lv_obj_t *l, const char *s)
{
    if (l && strcmp(lv_label_get_text(l), s)) lv_label_set_text(l, s);
}

static bool zh(void)
{
    return dash_i18n_get() == DASH_LANG_ZH;
}

static const lv_font_t *body_font(void)
{
    return zh() ? &dash_font_zh16 : &lv_font_montserrat_14;
}

static void sfx(dash_sfx_t s)
{
    if (s != DASH_SFX_NONE && !ar.muted && ar.sfx_cb) ar.sfx_cb(s);
}

static void save(void)
{
    if (ar.save_cb) ar.save_cb(ar.best, ar.muted);
}

static void stop_timer(void)
{
    if (ar.timer) lv_timer_delete(ar.timer);
    ar.timer = NULL;
}

static void start_timer(lv_timer_cb_t cb, uint32_t period)
{
    if (ar.timer) return;
    ar.last_tick = lv_tick_get();
    ar.timer = lv_timer_create(cb, period, NULL);
}

static uint32_t next_seed(void)
{
    ar.seed = ar.seed * 1664525u + 1013904223u + lv_tick_get();
    return ar.seed ? ar.seed : 1;
}

/* ------------------------------------------------------------------ wheel options */

static int option_count(wheel_set_t set)
{
    switch (set) {
    case SET_FOOD: return (int)(sizeof(food) / sizeof(food[0]));
    case SET_BREAK: return (int)(sizeof(pause) / sizeof(pause[0]));
    case SET_LUCK: return (int)(sizeof(luck) / sizeof(luck[0]));
    default: return ar.custom_n;
    }
}

static const char *option(wheel_set_t set, int i)
{
    const pair_t *p = set == SET_FOOD ? food : set == SET_BREAK ? pause : set == SET_LUCK ? luck : NULL;
    if (!p) return i < ar.custom_n ? ar.custom[i] : "";
    return zh() ? p[i].zh : p[i].en;
}

static const char *set_name(wheel_set_t set)
{
    static const dash_str_t names[SET_COUNT] = {S_WHEEL_SET_FOOD, S_WHEEL_SET_BREAK, S_WHEEL_SET_LUCK,
                                                S_WHEEL_SET_CUSTOM};
    return dash_tr(names[set]);
}

/* ------------------------------------------------------------------ wheel drawing */

static void wheel_cell(dash_pix_t *p, int cx, int cy, int cell, uint32_t rgb)
{
    dash_pix_rect(p, cx * cell, cy * cell, cell, cell, dash_argb(rgb));
}

/* A pixel wheel: coloured sectors with dark spokes, pegs on the rim, a cream hub. */
static void draw_wheel_into(dash_pix_t *p, int cells, int radius, int cell, float angle, int count,
                            const uint8_t *angles)
{
    dash_pix_clear(p, 0);
    const float c = (float)cells / 2.0f;
    const float span = 256.0f / (float)count;
    const int rot = (int)(angle * 256.0f / 360.0f);
    for (int y = 0; y < cells; ++y) {
        for (int x = 0; x < cells; ++x) {
            float dx = (float)x + 0.5f - c, dy = (float)y + 0.5f - c;
            float d2 = dx * dx + dy * dy;
            if (d2 > (float)(radius * radius)) continue;
            int a;
            if (angles) {
                a = angles[y * cells + x];
            } else {
                float t = atan2f(dx, -dy);
                if (t < 0) t += 6.2831853f;
                a = (int)(t * 256.0f / 6.2831853f);
            }
            int w = ((a - rot) % 256 + 256) % 256;
            int sector = (int)((float)w / span);
            float within = (float)w - (float)sector * span;
            uint32_t ink = sector_ink[sector % DASH_WHEEL_MAX];
            float r = sqrtf(d2);
            if (r > (float)radius - 1.2f) ink = 0x0C0B12;                       /* rim */
            else if (r > (float)radius - 2.6f && within < 2.5f) ink = 0xFFF6D8; /* pegs */
            else if (within < 1.2f * 36.0f / r && r > 4.5f) ink = 0x3B2A2E;      /* spokes */
            if (r < 4.5f) ink = r < 2.0f ? T_ACCENT : 0xFFF1D6;                  /* hub */
            wheel_cell(p, x, y, cell, ink);
        }
    }
    dash_pix_commit(p);
}

static void draw_pointer(void)
{
    if (!ar.pointer.px) return;
    static const char rows[7][12] = {"kkkkkkkkkkk", "krrrrrrrrrk", ".krrrrrrrk.", ".krrrrrrrk.",
                                     "..krrrrrk..", "...krrrk...", "....krk...."};
    dash_pix_clear(&ar.pointer, 0);
    dash_pix_chars(&ar.pointer, rows[0], 12, 11, 7, 0, 0, 2, palette, 0);
    dash_pix_commit(&ar.pointer);
}

static void show_result(void)
{
    if (!ar.result) return;
    /* Custom options may use any character: zh16 has them all, zh20 only the UI's own. */
    const lv_font_t *font = zh() && ar.set != SET_CUSTOM ? &dash_font_zh20 : &dash_font_zh16;
    if (lv_obj_get_style_text_font(ar.result, 0) != font) {
        int lh = lv_font_get_line_height(font);
        lv_obj_set_style_text_font(ar.result, font, 0);
        lv_obj_set_height(ar.result, lh);
        lv_obj_set_y(ar.result, (46 - lh) / 2);
    }
    int i = ar.wheel.spinning || ar.wheel.result < 0 ? ar.wheel.sector : ar.wheel.result;
    set_value(ar.result, option(ar.set, i));
    lv_color_t ink = lv_color_hex(!ar.wheel.spinning && ar.wheel.result >= 0 ? T_ACCENT : T_TEXT);
    if (!lv_color_eq(ink, lv_obj_get_style_text_color(ar.result, 0))) lv_obj_set_style_text_color(ar.result, ink, 0);
}

static void draw_disc(void)
{
    if (!ar.disc.px) return;
    draw_wheel_into(&ar.disc, WHEEL_CELLS, WHEEL_R, WHEEL_CELL, ar.wheel.angle, ar.wheel.count, ar.angles);
    ar.drawn_angle = ar.wheel.angle;
}

/* ------------------------------------------------------------------ fish drawing */

static void draw_kiki(int look)
{
    if (!ar.kiki.px || look == ar.look) return;
    ar.look = look;
    dash_pix_clear(&ar.kiki, 0);
    dash_cat_draw_look_into(&ar.kiki, look, 0, 0, 2);
    dash_pix_commit(&ar.kiki);
}

static void draw_item(int i, int kind)
{
    if (!ar.item_pix[i].px || ar.item_kind[i] == kind) return;
    ar.item_kind[i] = kind;
    dash_pix_clear(&ar.item_pix[i], 0);
    dash_pix_chars(&ar.item_pix[i], items[kind][0], 9, 8, 8, 0, 0, DASH_FISH_ITEM / 8, palette, dash_argb(0x3B2A2E));
    dash_pix_commit(&ar.item_pix[i]);
}

static void draw_hud(void)
{
    const dash_fish_t *g = &ar.game;
    if (!ar.hud.px || (g->score == ar.hud_score && g->best == ar.hud_best && g->lives == ar.hud_lives)) return;
    ar.hud_score = g->score;
    ar.hud_best = g->best;
    ar.hud_lives = g->lives;
    char buf[24];
    dash_pix_clear(&ar.hud, 0);
    snprintf(buf, sizeof(buf), "%u", (unsigned)g->score);
    dash_pix_text(&ar.hud, buf, 0, 1, 2, dash_argb(T_TEXT));
    snprintf(buf, sizeof(buf), "BEST %u", (unsigned)g->best);
    int w = dash_pix_text_width(buf, 1);
    dash_pix_text(&ar.hud, buf, (220 - w) / 2, 4, 1, dash_argb(T_MUTED));
    for (int i = 0; i < DASH_FISH_LIVES; ++i) {
        static const uint32_t on[128] = {['r'] = 0xFF6B6B}, off[128] = {['r'] = 0x3A3548};
        dash_pix_chars(&ar.hud, heart[0], 8, 7, 6, 220 - (DASH_FISH_LIVES - i) * 16, 1, 2,
                       i < g->lives ? on : off, 0);
    }
    dash_pix_commit(&ar.hud);
}

static void draw_sky(void)
{
    if (!ar.sky.px) return;
    for (int y = 0; y < DASH_FISH_FIELD_H; ++y) {
        /* night violet fading to the floor, in 4-px bands */
        int band = y / 4;
        uint32_t r = 0x1B + band * (0x3A - 0x1B) / 46, g = 0x1F + band * (0x2F - 0x1F) / 46,
                 b = 0x3B + band * (0x63 - 0x3B) / 46;
        dash_pix_rect(&ar.sky, 0, y, DASH_FISH_FIELD_W, 1, dash_argb((r << 16) | (g << 8) | b));
    }
    static const int stars[][2] = {{14, 12}, {52, 30}, {96, 8}, {141, 22}, {188, 14}, {206, 44},
                                   {30, 58}, {120, 50}, {170, 70}, {70, 84}};
    for (size_t i = 0; i < sizeof(stars) / sizeof(stars[0]); ++i) {
        dash_pix_rect(&ar.sky, stars[i][0], stars[i][1], 2, 2, dash_argb(i % 3 ? 0xFFF1D6 : 0xFFD166));
    }
    dash_pix_rect(&ar.sky, 0, DASH_FISH_FIELD_H - 10, DASH_FISH_FIELD_W, 10, dash_argb(T_FLOOR));
    dash_pix_rect(&ar.sky, 0, DASH_FISH_FIELD_H - 10, DASH_FISH_FIELD_W, 2, dash_argb(T_FLOOR_EDGE));
    dash_pix_commit(&ar.sky);
}

static void banner(const char *s)
{
    if (!ar.banner) return;
    lv_obj_set_hidden(ar.banner, s == NULL);
    if (s) set_value(ar.banner_text, s);
}

static void place(lv_obj_t *o, int x, int y)
{
    if (lv_obj_get_x(o) != x || lv_obj_get_y(o) != y) lv_obj_set_pos(o, x, y);
}

static void sync_fish(void)
{
    const dash_fish_t *g = &ar.game;
    for (int i = 0; i < DASH_FISH_MAX; ++i) {
        const dash_fish_item_t *it = &g->items[i];
        lv_obj_t *img = ar.item_pix[i].img;
        if (!img) continue;
        bool visible = it->live;
        if (lv_obj_is_hidden(img) == visible) lv_obj_set_hidden(img, !visible);
        if (!visible) continue;
        draw_item(i, it->kind);
        place(img, it->x, it->y_q8 / 256);
    }
    if (ar.kiki.img) place(ar.kiki.img, g->cat_x - KIKI / 2, DASH_FISH_FIELD_H - KIKI);
    int look = DASH_LOOK_IDLE;
    if ((int32_t)(ar.look_until - lv_tick_get()) > 0) look = ar.hold_look;
    else if (g->over) look = g->new_best ? DASH_LOOK_HAPPY : DASH_LOOK_WORRIED;
    draw_kiki(look);
    draw_hud();
}

static void hold_look(int look)
{
    ar.hold_look = look;
    ar.look_until = lv_tick_get() + LOOK_HOLD_MS;
}

static void fish_over(void)
{
    char buf[96];
    snprintf(buf, sizeof(buf), "%s\n", dash_tr(S_FISH_OVER));
    size_t n = strlen(buf);
    snprintf(buf + n, sizeof(buf) - n, dash_tr(S_FISH_SCORE_FMT), (unsigned)ar.game.score);
    n = strlen(buf);
    snprintf(buf + n, sizeof(buf) - n, "%s%s\n%s", ar.game.new_best ? "  " : "",
             ar.game.new_best ? dash_tr(S_FISH_NEW_BEST) : "", dash_tr(S_FISH_AGAIN));
    banner(buf);
    ar.over_at = lv_tick_get();
    if (ar.game.best > ar.best) {
        ar.best = ar.game.best;
        save();
    }
}

static void fish_tick(lv_timer_t *t)
{
    (void)t;
    uint32_t dt = lv_tick_elaps(ar.last_tick);
    ar.last_tick += dt;
    dash_sfx_t s = dash_fish_step(&ar.game, dt);
    if (s == DASH_SFX_CATCH) hold_look(DASH_LOOK_FISH);
    if (s == DASH_SFX_BONUS) hold_look(DASH_LOOK_HAPPY);
    if (s == DASH_SFX_MISS && ar.game.running) hold_look(DASH_LOOK_WORRIED);
    sfx(s);
    sync_fish();
    if (!ar.game.running) {
        stop_timer();
        fish_over();
        sync_fish();
    }
}

static void fish_start(void)
{
    if (ar.game.running) return;
    if (ar.game.over && lv_tick_elaps(ar.over_at) < 800) return; /* the release of a frantic drag */
    uint32_t best = ar.best;
    dash_fish_init(&ar.game, next_seed(), best);
    ar.game.cat_x = DASH_FISH_FIELD_W / 2;
    dash_fish_start(&ar.game);
    ar.look_until = 0;
    banner(NULL);
    sync_fish();
    start_timer(fish_tick, FRAME_MS);
}

static void field_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED) {
        fish_start();
        return;
    }
    lv_indev_t *indev = lv_indev_active();
    if (!indev || !ar.field) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(ar.field, &a);
    int dx = (int)(p.x - a.x1) - ar.game.cat_x;
    dash_fish_move(&ar.game, dx > 12 ? 12 : dx < -12 ? -12 : dx); /* follows the finger, Kiki-speed */
    if (!ar.game.running) sync_fish();
}

/* ------------------------------------------------------------------ views */

static void build_view(view_t v);

static void build_view_async(void *v)
{
    build_view((view_t)(intptr_t)v);
}

/* The card belongs to the view being replaced: switch after its click event returns. */
static void card_clicked(lv_event_t *e)
{
    ar.menu_focus = (int)(intptr_t)lv_event_get_user_data(e);
    lv_async_call(build_view_async, (void *)(intptr_t)(ar.menu_focus ? VIEW_WHEEL : VIEW_FISH));
}

static void show_menu_focus(void)
{
    for (int i = 0; i < 2; ++i) {
        if (!ar.cards[i]) continue;
        int32_t w = i == ar.menu_focus ? 2 : 0;
        if (lv_obj_get_style_border_width(ar.cards[i], 0) != w) lv_obj_set_style_border_width(ar.cards[i], w, 0);
    }
}

static lv_obj_t *menu_card(int i, int y, const char *name, const char *sub)
{
    rect(ar.view, 12, y + 2, 220, 102, T_SHADOW, T_RADIUS);
    lv_obj_t *c = ar.cards[i] = rect(ar.view, 10, y, 220, 102, T_CARD, T_RADIUS);
    lv_obj_set_style_bg_color(c, lv_color_hex(T_LINE), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(c, lv_color_hex(T_ACCENT), 0);
    lv_obj_set_clickable(c, true);
    lv_obj_add_event_cb(c, card_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    text(c, 88, 24, 124, 1, zh() ? &dash_font_zh20 : &lv_font_montserrat_20, T_TEXT, LV_TEXT_ALIGN_LEFT, name);
    text(c, 88, 56, 124, 1, body_font(), T_MUTED, LV_TEXT_ALIGN_LEFT, sub);
    return c;
}

static void build_menu(void)
{
    char buf[48];
    snprintf(buf, sizeof(buf), dash_tr(S_FISH_BEST_FMT), (unsigned)ar.best);
    lv_obj_t *c = menu_card(0, 38, dash_tr(S_FISH_NAME), buf);
    if (dash_pix_create(&ar.menu_kiki, c, KIKI, KIKI)) {
        lv_obj_set_pos(ar.menu_kiki.img, 12, (102 - KIKI) / 2);
        dash_cat_draw_look_into(&ar.menu_kiki, DASH_LOOK_FISH, 0, 0, 2);
        dash_pix_commit(&ar.menu_kiki);
    }
    snprintf(buf, sizeof(buf), dash_tr(S_WHEEL_SET_FMT), set_name(ar.set));
    c = menu_card(1, 150, dash_tr(S_WHEEL_NAME), buf);
    if (dash_pix_create(&ar.menu_wheel, c, 64, 64)) {
        lv_obj_set_pos(ar.menu_wheel.img, 12, (102 - 64) / 2);
        draw_wheel_into(&ar.menu_wheel, 32, 15, 2, 15.0f, option_count(ar.set), NULL);
    }
    show_menu_focus();
}

static void build_fish(void)
{
    if (dash_pix_create(&ar.hud, ar.view, 220, 16)) lv_obj_set_pos(ar.hud.img, FIELD_X, 33);
    ar.field = rect(ar.view, FIELD_X, FIELD_Y, DASH_FISH_FIELD_W, DASH_FISH_FIELD_H, 0x1B1F3B, 6);
    lv_obj_set_style_clip_corner(ar.field, true, 0);
    lv_obj_set_clickable(ar.field, true);
    lv_obj_set_gesture_bubble(ar.field, false); /* a sideways drag steers Kiki, not the pages */
    lv_obj_add_event_cb(ar.field, field_event, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(ar.field, field_event, LV_EVENT_CLICKED, NULL);
    if (dash_pix_create(&ar.sky, ar.field, DASH_FISH_FIELD_W, DASH_FISH_FIELD_H)) {
        lv_obj_set_pos(ar.sky.img, 0, 0);
        draw_sky();
    }
    for (int i = 0; i < DASH_FISH_MAX; ++i) {
        ar.item_kind[i] = -1;
        if (dash_pix_create(&ar.item_pix[i], ar.field, DASH_FISH_ITEM, DASH_FISH_ITEM)) {
            lv_obj_set_hidden(ar.item_pix[i].img, true);
        }
    }
    ar.look = -1;
    if (dash_pix_create(&ar.kiki, ar.field, KIKI, KIKI)) lv_obj_set_pos(ar.kiki.img, 0, 0);
    ar.banner = rect(ar.field, 18, 34, DASH_FISH_FIELD_W - 36, 84, T_CARD, T_RADIUS);
    lv_obj_set_style_bg_opa(ar.banner, LV_OPA_90, 0);
    ar.banner_text = text(ar.banner, 6, 4, DASH_FISH_FIELD_W - 48, 4, zh() ? &dash_font_zh16 : &lv_font_montserrat_14,
                          T_TEXT, LV_TEXT_ALIGN_CENTER, "");
    text(ar.view, 10, 242, 220, 1, zh() ? &dash_font_zh12 : &lv_font_montserrat_12, T_MUTED, LV_TEXT_ALIGN_CENTER,
         dash_tr(S_FISH_HINT));
    dash_fish_init(&ar.game, next_seed(), ar.best); /* every visit starts at the ready screen */
    ar.hud_lives = -1;
    banner(dash_tr(S_FISH_READY));
    sync_fish();
}

static void wheel_tick(lv_timer_t *t)
{
    (void)t;
    uint32_t dt = lv_tick_elaps(ar.last_tick);
    ar.last_tick += dt;
    dash_sfx_t s = dash_wheel_step(&ar.wheel, dt);
    if (s == DASH_SFX_TICK) ar.bump_until = lv_tick_get() + 70;
    sfx(s);
    if (ar.pointer.img) place(ar.pointer.img, 109 + ((int32_t)(ar.bump_until - lv_tick_get()) > 0 ? -3 : 0), 64);
    if (ar.wheel.angle != ar.drawn_angle) draw_disc();
    show_result();
    if (!ar.wheel.spinning && (int32_t)(ar.bump_until - lv_tick_get()) <= 0) stop_timer();
}

static void spin_clicked(lv_event_t *e)
{
    (void)e;
    dash_wheel_kick(&ar.wheel);
    start_timer(wheel_tick, WHEEL_FRAME_MS);
}

static void set_wheel(wheel_set_t set)
{
    ar.set = set;
    dash_wheel_init(&ar.wheel, option_count(set), next_seed());
    if (ar.theme) {
        char buf[48];
        snprintf(buf, sizeof(buf), dash_tr(S_WHEEL_SET_FMT), set_name(set));
        set_value(ar.theme, buf);
    }
    draw_disc();
    show_result();
}

static void theme_clicked(lv_event_t *e)
{
    (void)e;
    if (ar.wheel.spinning) return;
    wheel_set_t next = (wheel_set_t)((ar.set + 1) % SET_COUNT);
    if (next == SET_CUSTOM && ar.custom_n < DASH_WHEEL_MIN) next = SET_FOOD;
    set_wheel(next);
}

static lv_obj_t *button(int x, int y, int w, int h, uint32_t ink)
{
    lv_obj_t *b = rect(ar.view, x, y, w, h, T_CARD, T_RADIUS);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(ink), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(T_LINE), LV_STATE_PRESSED);
    lv_obj_set_clickable(b, true);
    return b;
}

static void build_wheel(void)
{
    lv_obj_t *chip = button(10, 32, 220, 30, T_LINE);
    lv_obj_add_event_cb(chip, theme_clicked, LV_EVENT_CLICKED, NULL);
    ar.theme = text(chip, 8, (30 - lv_font_get_line_height(body_font())) / 2, 204, 1, body_font(), T_INFO,
                    LV_TEXT_ALIGN_CENTER, "");
    if (!ar.angles) {
        ar.angles = lv_malloc(WHEEL_CELLS * WHEEL_CELLS);
        if (ar.angles) {
            const float c = WHEEL_CELLS / 2.0f;
            for (int y = 0; y < WHEEL_CELLS; ++y) {
                for (int x = 0; x < WHEEL_CELLS; ++x) {
                    float t = atan2f((float)x + 0.5f - c, c - (float)y - 0.5f);
                    if (t < 0) t += 6.2831853f;
                    ar.angles[y * WHEEL_CELLS + x] = (uint8_t)((int)(t * 256.0f / 6.2831853f) & 255);
                }
            }
        }
    }
    if (dash_pix_create(&ar.disc, ar.view, WHEEL_PX, WHEEL_PX)) lv_obj_set_pos(ar.disc.img, 45, 68);
    if (dash_pix_create(&ar.pointer, ar.view, 22, 14)) {
        lv_obj_set_pos(ar.pointer.img, 109, 64);
        draw_pointer();
    }
    rect(ar.view, 12, 228, 140, 46, T_SHADOW, T_RADIUS);
    lv_obj_t *card = rect(ar.view, 10, 226, 140, 46, T_CARD, T_RADIUS);
    ar.result = text(card, 4, (46 - lv_font_get_line_height(&dash_font_zh20)) / 2, 132, 1,
                     zh() ? &dash_font_zh20 : &dash_font_zh16, T_TEXT, LV_TEXT_ALIGN_CENTER, "");
    lv_obj_t *spin = button(158, 226, 72, 46, T_ACCENT);
    lv_obj_add_event_cb(spin, spin_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = text(spin, 2, (46 - lv_font_get_line_height(body_font())) / 2, 68, 1, body_font(), T_ACCENT,
                       LV_TEXT_ALIGN_CENTER, dash_tr(S_WHEEL_SPIN));
    (void)l;
    if (ar.set == SET_CUSTOM && ar.custom_n < DASH_WHEEL_MIN) ar.set = SET_FOOD;
    if (ar.wheel.count != option_count(ar.set) || !ar.wheel.count) set_wheel(ar.set);
    else {
        char buf[48];
        snprintf(buf, sizeof(buf), dash_tr(S_WHEEL_SET_FMT), set_name(ar.set));
        set_value(ar.theme, buf);
        draw_disc();
        show_result();
    }
    if (ar.wheel.spinning) start_timer(wheel_tick, WHEEL_FRAME_MS);
}

static void clear_view(void)
{
    stop_timer();
    if (ar.view) lv_obj_delete(ar.view); /* images first, then the buffers they show */
    dash_pix_destroy(&ar.menu_kiki);
    dash_pix_destroy(&ar.menu_wheel);
    dash_pix_destroy(&ar.hud);
    dash_pix_destroy(&ar.sky);
    dash_pix_destroy(&ar.kiki);
    for (int i = 0; i < DASH_FISH_MAX; ++i) dash_pix_destroy(&ar.item_pix[i]);
    dash_pix_destroy(&ar.disc);
    dash_pix_destroy(&ar.pointer);
    ar.view = ar.field = ar.banner = ar.banner_text = ar.result = ar.theme = NULL;
    memset(ar.cards, 0, sizeof(ar.cards));
}

static void build_view(view_t v)
{
    if (!ar.pane) return;
    clear_view();
    if (ar.game.running) { /* leaving mid-game ends it */
        ar.game.running = false;
        ar.game.over = false;
    }
    ar.current = v;
    ar.view = lv_obj_create(ar.pane);
    lv_obj_remove_style_all(ar.view);
    lv_obj_set_size(ar.view, LV_PCT(100), LV_PCT(100)); /* the new pane has no layout yet */
    lv_obj_set_scrollable(ar.view, false);
    lv_obj_move_to_index(ar.view, 0); /* below the title and mute button */
    set_value(ar.title, dash_tr(v == VIEW_FISH ? S_FISH_NAME : v == VIEW_WHEEL ? S_WHEEL_NAME : S_ARCADE_TITLE));
    if (v == VIEW_MENU) build_menu();
    else if (v == VIEW_FISH) build_fish();
    else build_wheel();
}

static void set_mute_label(void)
{
    set_value(ar.mute_label, ar.muted ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);
    lv_color_t ink = lv_color_hex(ar.muted ? T_GREY : T_ACCENT);
    if (ar.mute_label && !lv_color_eq(ink, lv_obj_get_style_text_color(ar.mute_label, 0))) {
        lv_obj_set_style_text_color(ar.mute_label, ink, 0);
    }
}

static void mute_clicked(lv_event_t *e)
{
    (void)e;
    ar.muted = !ar.muted;
    set_mute_label();
    save();
}

void dash_arcade_ui_create(lv_obj_t *pane)
{
    ar.pane = pane;
    ar.title = text(pane, DASH_TOOL_TITLE_X, 3, 136, 1, zh() ? &dash_font_zh20 : &lv_font_montserrat_20, T_TEXT,
                    LV_TEXT_ALIGN_LEFT, "");
    /* 44 x 30: a fingertip-sized target clear of the language switch above it. */
    lv_obj_t *mute = rect(pane, 190, 0, 44, 30, T_BG, 6);
    lv_obj_set_style_bg_color(mute, lv_color_hex(T_LINE), LV_STATE_PRESSED);
    lv_obj_set_clickable(mute, true);
    lv_obj_add_event_cb(mute, mute_clicked, LV_EVENT_CLICKED, NULL);
    ar.mute_label = text(mute, 0, 6, 44, 1, &lv_font_montserrat_16, T_ACCENT, LV_TEXT_ALIGN_CENTER, "");
    set_mute_label();
    build_view(VIEW_MENU);
}

void dash_arcade_ui_destroy(void)
{
    stop_timer();
    lv_async_call_cancel(build_view_async, (void *)(intptr_t)VIEW_FISH);
    lv_async_call_cancel(build_view_async, (void *)(intptr_t)VIEW_WHEEL);
    dash_pix_destroy(&ar.menu_kiki);
    dash_pix_destroy(&ar.menu_wheel);
    dash_pix_destroy(&ar.hud);
    dash_pix_destroy(&ar.sky);
    dash_pix_destroy(&ar.kiki);
    for (int i = 0; i < DASH_FISH_MAX; ++i) dash_pix_destroy(&ar.item_pix[i]);
    dash_pix_destroy(&ar.disc);
    dash_pix_destroy(&ar.pointer);
    if (ar.angles) lv_free(ar.angles);
    ar.angles = NULL;
    /* The pane (and every object above) is deleted by its owner. */
    ar.pane = ar.view = ar.title = ar.mute_label = ar.field = ar.banner = ar.banner_text = NULL;
    ar.result = ar.theme = NULL;
    memset(ar.cards, 0, sizeof(ar.cards));
    ar.game.running = false;
    ar.wheel.spinning = false;
    ar.wheel.vel = 0.0f;
}

void dash_arcade_ui_turn(int steps)
{
    if (!ar.view) return;
    switch (ar.current) {
    case VIEW_MENU:
        ar.menu_focus = ((ar.menu_focus + steps) % 2 + 2) % 2;
        show_menu_focus();
        break;
    case VIEW_FISH:
        dash_fish_move(&ar.game, steps * DASH_FISH_STEP_PX);
        sync_fish();
        break;
    case VIEW_WHEEL:
        dash_wheel_impulse(&ar.wheel, steps);
        if (ar.wheel.spinning) start_timer(wheel_tick, WHEEL_FRAME_MS);
        break;
    }
}

void dash_arcade_ui_click(void)
{
    if (!ar.view) return;
    switch (ar.current) {
    case VIEW_MENU: build_view(ar.menu_focus ? VIEW_WHEEL : VIEW_FISH); break;
    case VIEW_FISH: fish_start(); break;
    case VIEW_WHEEL: spin_clicked(NULL); break;
    }
}

bool dash_arcade_ui_back(void)
{
    if (!ar.view || ar.current == VIEW_MENU) return false;
    build_view(VIEW_MENU);
    return true;
}

void dash_arcade_ui_set_sfx_cb(dash_ui_sfx_cb_t cb)
{
    ar.sfx_cb = cb;
}

void dash_arcade_ui_set_save_cb(dash_ui_arcade_save_cb_t cb)
{
    ar.save_cb = cb;
}

void dash_arcade_ui_restore(uint32_t fish_best, bool muted)
{
    ar.best = fish_best;
    ar.muted = muted;
    ar.game.best = ar.game.best > fish_best ? ar.game.best : fish_best;
    set_mute_label();
}

int dash_arcade_ui_set_custom(const char *csv)
{
    ar.custom_n = 0;
    memset(ar.custom, 0, sizeof(ar.custom));
    for (const char *p = csv ? csv : ""; *p && ar.custom_n < DASH_WHEEL_MAX;) {
        const char *end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        while (len && (unsigned char)*p == ' ') ++p, --len;
        while (len && (unsigned char)p[len - 1] == ' ') --len;
        if (len) {
            if (len >= OPTION_MAX) {
                len = OPTION_MAX - 1;
                while (len && ((unsigned char)p[len] & 0xC0) == 0x80) --len;
            }
            memcpy(ar.custom[ar.custom_n], p, len);
            ar.custom[ar.custom_n][len] = '\0';
            ++ar.custom_n;
        }
        if (!end) break;
        p = end + 1;
    }
    if (ar.custom_n < DASH_WHEEL_MIN) ar.custom_n = 0;
    if (ar.set == SET_CUSTOM || ar.custom_n) {
        /* A new list shows at once if the wheel is open; otherwise it is next time. */
        if (ar.custom_n) ar.set = SET_CUSTOM;
        else ar.set = SET_FOOD;
        if (ar.current == VIEW_WHEEL && ar.disc.px && !ar.wheel.spinning) set_wheel(ar.set);
        else ar.wheel.count = 0;
    }
    return ar.custom_n;
}
