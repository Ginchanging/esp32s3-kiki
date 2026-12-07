#include "dash_clock_ui.h"

#include <string.h>

#include "dash_i18n.h"
#include "dash_theme.h"

LV_FONT_DECLARE(dash_font_zh12)

#define TICK_MS 250u
#define HUD_MS 1500u
#define HUD_W 148
#define HUD_H 36
#define HUD_Y (DASH_UI_H - HUD_H - 8)

static struct {
    int style;
    bool open;
    dash_ui_clock_style_cb_t style_cb;

    dash_clock_env_t env;
    bool have_env;
    int64_t base_utc;
    uint32_t base_tick;

    /* live objects while overlay != NULL */
    lv_obj_t *overlay;
    lv_obj_t *face_root;
    lv_obj_t *hud;
    lv_obj_t *hud_name;
    lv_obj_t *hud_dots[DASH_CLOCK_STYLES];
    lv_obj_t *veil;
    lv_timer_t *tick_timer;
    lv_timer_t *hud_timer;

    int built_style;
    int64_t last_sec;
    bool last_valid;
    bool last_sensor;
    int last_temp10;
    int last_hum;
} clk = {.style = DASH_CLOCK_PIXEL, .built_style = -1, .last_sec = -1};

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

static int64_t current_utc(void)
{
    if (!clk.have_env || !clk.env.clock_valid) return 0;
    uint32_t elapsed_s = lv_tick_elaps(clk.base_tick) / 1000u;
    return clk.base_utc + (int64_t)elapsed_s;
}

static void refresh_face(bool force)
{
    if (!clk.overlay || clk.built_style < 0 || clk.built_style >= DASH_CLOCK_STYLES) return;
    int64_t utc = current_utc();
    bool valid = clk.have_env && clk.env.clock_valid;
    int temp10 = (clk.have_env && clk.env.sensor_valid) ? (int)(clk.env.temp_c * 10.0f + (clk.env.temp_c >= 0 ? 0.5f : -0.5f)) : 0;
    int hum = (clk.have_env && clk.env.sensor_valid) ? (int)(clk.env.humidity + 0.5f) : 0;
    bool sensor_changed = (clk.have_env && clk.env.sensor_valid) != clk.last_sensor ||
                          (clk.last_sensor && (temp10 != clk.last_temp10 || hum != clk.last_hum));
    if (!force && valid == clk.last_valid && (!valid || utc == clk.last_sec) && !sensor_changed) return;

    clk.last_sec = utc;
    clk.last_valid = valid;
    clk.last_sensor = clk.have_env && clk.env.sensor_valid;
    clk.last_temp10 = temp10;
    clk.last_hum = hum;

    dash_clock_env_t env = clk.env;
    env.utc = utc;
    dash_clock_tm_t tm;
    dash_clock_local(utc, valid, &tm);
    dash_clock_faces[clk.built_style].update(&tm, &env, force);
}

static void sync_veil(void)
{
    if (!clk.veil) return;
    bool dim = clk.have_env && clk.env.night;
    if (lv_obj_is_hidden(clk.veil) == dim) lv_obj_set_hidden(clk.veil, !dim);
}

static void hud_hide_cb(lv_timer_t *t)
{
    (void)t;
    clk.hud_timer = NULL; /* one-shot */
    if (clk.hud) lv_obj_set_hidden(clk.hud, true);
}

static void sync_hud(bool reveal)
{
    if (!clk.hud) return;
    static const dash_str_t names[DASH_CLOCK_STYLES] = {
        S_CLOCK_PIXEL, S_CLOCK_FLIP, S_CLOCK_RECT, S_CLOCK_BIG,
        S_CLOCK_POSTER, S_CLOCK_VFD, S_CLOCK_WORD,
    };
    lv_label_set_text(clk.hud_name, dash_tr(names[clk.style]));
    for (int i = 0; i < DASH_CLOCK_STYLES; ++i) {
        bool cur = i == clk.style;
        lv_obj_set_style_bg_color(clk.hud_dots[i], lv_color_hex(cur ? T_ACCENT : T_GREY), 0);
        lv_obj_set_size(clk.hud_dots[i], cur ? 8 : 5, 5);
    }
    if (!reveal) return;
    lv_obj_set_hidden(clk.hud, false);
    if (clk.hud_timer) {
        lv_timer_reset(clk.hud_timer);
    } else {
        clk.hud_timer = lv_timer_create(hud_hide_cb, HUD_MS, NULL);
        if (clk.hud_timer) lv_timer_set_repeat_count(clk.hud_timer, 1);
    }
}

static void tear_down_face(bool objects_alive)
{
    int prev = clk.built_style;
    clk.built_style = -1;
    if (objects_alive && clk.face_root) {
        /* Stop animations and remove children BEFORE freeing pixel buffers. */
        if (prev >= 0 && prev < DASH_CLOCK_STYLES) {
            lv_obj_delete(clk.face_root);
            clk.face_root = NULL;
            dash_clock_faces[prev].free();
        } else {
            lv_obj_delete(clk.face_root);
            clk.face_root = NULL;
        }
    } else {
        clk.face_root = NULL;
        if (prev >= 0 && prev < DASH_CLOCK_STYLES) dash_clock_faces[prev].free();
    }
}

static void build_face(void)
{
    if (!clk.overlay) return;
    tear_down_face(true);
    lv_obj_t *fr = clk.face_root = rect(clk.overlay, 0, 0, DASH_UI_W, DASH_UI_H, T_BG, 0);
    lv_obj_set_style_bg_opa(fr, LV_OPA_TRANSP, 0);
    /* Keep face_root below hud and veil. */
    lv_obj_move_to_index(fr, 0);
    clk.built_style = clk.style;
    dash_clock_faces[clk.style].build(fr);
    clk.last_sec = -1;
    refresh_face(true);
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    refresh_face(false);
}

static void overlay_clicked(lv_event_t *e)
{
    (void)e;
    dash_clock_ui_hide();
}

static void overlay_gesture(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    lv_indev_wait_release(indev); /* prevent a click event at the end of a swipe */
    if (!clk.overlay) return;
    if (dir == LV_DIR_LEFT) dash_clock_ui_step(1);
    else if (dir == LV_DIR_RIGHT) dash_clock_ui_step(-1);
}

static void stop_timers(void)
{
    if (clk.tick_timer) {
        lv_timer_delete(clk.tick_timer);
        clk.tick_timer = NULL;
    }
    if (clk.hud_timer) {
        lv_timer_delete(clk.hud_timer);
        clk.hud_timer = NULL;
    }
}

void dash_clock_ui_show(lv_obj_t *scr)
{
    if (!scr) return;
    clk.open = true;
    if (clk.overlay) {
        refresh_face(true);
        sync_veil();
        return;
    }
    lv_obj_t *o = clk.overlay = rect(scr, 0, 0, DASH_UI_W, DASH_UI_H, T_BG, 0);
    lv_obj_set_clickable(o, true);
    lv_obj_set_gesture_bubble(o, false); /* swipes stay here, never page or open CC */
    lv_obj_add_event_cb(o, overlay_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(o, overlay_gesture, LV_EVENT_GESTURE, NULL);

    /* Bottom pill HUD: shown briefly when switching styles. */
    lv_obj_t *h = clk.hud = rect(o, (DASH_UI_W - HUD_W) / 2, HUD_Y, HUD_W, HUD_H, 0x181523, 12);
    lv_obj_set_style_border_width(h, 1, 0);
    lv_obj_set_style_border_color(h, lv_color_hex(0x46405A), 0);
    const lv_font_t *sf = dash_i18n_get() == DASH_LANG_ZH ? &dash_font_zh12 : &lv_font_montserrat_12;
    lv_obj_t *lbl = clk.hud_name = lv_label_create(h);
    lv_obj_set_pos(lbl, 4, 4);
    lv_obj_set_size(lbl, HUD_W - 8, lv_font_get_line_height(sf));
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_font(lbl, sf, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(T_TEXT), 0);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(lbl, "");

    lv_obj_t *dots = rect(h, 0, HUD_H - 12, HUD_W, 10, 0, 0);
    lv_obj_set_style_bg_opa(dots, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(dots, 6, 0);
    for (int i = 0; i < DASH_CLOCK_STYLES; ++i) {
        clk.hud_dots[i] = rect(dots, 0, 0, 5, 5, T_GREY, 3);
    }
    lv_obj_set_hidden(h, true);

    /* Night dimming veil: non-clickable so a single tap still exits cleanly. */
    clk.veil = rect(o, 0, 0, DASH_UI_W, DASH_UI_H, 0x000000, 0);
    lv_obj_set_style_bg_opa(clk.veil, LV_OPA_50, 0);
    lv_obj_set_hidden(clk.veil, true);

    build_face();
    sync_hud(false);
    sync_veil();
    clk.tick_timer = lv_timer_create(tick_cb, TICK_MS, NULL);
}

void dash_clock_ui_hide(void)
{
    clk.open = false;
    stop_timers();
    if (!clk.overlay) return;
    int prev = clk.built_style;
    clk.built_style = -1;
    lv_obj_delete(clk.overlay); /* deletes face_root + images first */
    if (prev >= 0 && prev < DASH_CLOCK_STYLES) dash_clock_faces[prev].free();
    clk.overlay = clk.face_root = clk.hud = clk.hud_name = clk.veil = NULL;
    memset(clk.hud_dots, 0, sizeof(clk.hud_dots));
}

bool dash_clock_ui_is_open(void)
{
    return clk.open;
}

void dash_clock_ui_destroy(void)
{
    /* Screen is about to be deleted by rebuild(); keep clk.open so rebuild() re-hangs it. */
    stop_timers();
    tear_down_face(false);
    clk.overlay = clk.face_root = clk.hud = clk.hud_name = clk.veil = NULL;
    memset(clk.hud_dots, 0, sizeof(clk.hud_dots));
}

void dash_clock_ui_update(const dash_state_t *st, int64_t now, bool night)
{
    if (!st) return;
    bool new_utc = !clk.have_env || !clk.env.clock_valid || now != clk.base_utc;
    clk.env.clock_valid = st->clock_valid;
    clk.env.sensor_valid = st->sensor_valid;
    clk.env.temp_c = st->temp_c;
    clk.env.humidity = st->humidity;
    clk.env.night = night;
    clk.have_env = true;
    if (st->clock_valid && new_utc) {
        clk.base_utc = now;
        clk.base_tick = lv_tick_get();
    }
    if (clk.overlay) {
        sync_veil();
        refresh_face(false);
    }
}

void dash_clock_ui_set_style(int style, bool show_hud)
{
    int next = dash_clock_style_clamp(style);
    bool changed = next != clk.style;
    clk.style = next;
    if (changed && clk.style_cb) clk.style_cb(clk.style);
    if (clk.overlay) {
        if (clk.built_style != clk.style) build_face();
        sync_hud(show_hud);
    }
}

void dash_clock_ui_step(int delta)
{
    if (!delta) return;
    dash_clock_ui_set_style(dash_clock_style_step(clk.style, delta), true);
}

int dash_clock_ui_style(void)
{
    return clk.style;
}

void dash_clock_ui_restore_style(int style)
{
    clk.style = dash_clock_style_clamp(style);
}

void dash_clock_ui_set_style_cb(dash_ui_clock_style_cb_t cb)
{
    clk.style_cb = cb;
}
