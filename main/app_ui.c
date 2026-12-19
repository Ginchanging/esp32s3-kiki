/*
 * UI task: owns LVGL. Frames go to the ILI9341 (app_lcd.c); if the SPI bus
 * cannot be set up the display stays "headless" and drops them. Either way,
 * in mirror mode the flush callback also streams them to scripts/mirror.py:
 *
 *   @F <x1> <y1> <x2> <y2> <fnv1a-hex> <base64(RLE(RGB565 LE))>\n
 *
 * RLE: control byte c; c & 0x80 -> repeat next pixel (c & 0x7F) + 1 times,
 * otherwise c + 1 literal pixels follow. A frame line that another task's
 * printf corrupted fails the checksum; the viewer then asks for MIRROR full.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "campus_net.h"
#include "dash_ui.h"
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#if !defined(DASH_LV_CONF_USED)
#error "LVGL is not using third_party/lv_conf.h"
#endif

#define MIRROR_ROWS 8 /* rows per serial line */
#define MIRROR_PX (DASH_UI_W * MIRROR_ROWS)
#define MIRROR_RLE_BYTES (MIRROR_PX * 2 + MIRROR_PX / 128 + 8)

static uint32_t flushes;
static uint32_t flush_px;
static uint32_t mirror_bytes;

typedef struct {
    uint8_t rle[MIRROR_RLE_BYTES];
    char line[64 + ((MIRROR_RLE_BYTES + 2) / 3) * 4 + 2];
} mirror_buffers_t;

static mirror_buffers_t *mirror_buffers;

static uint32_t tick_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static size_t rle_encode(const uint16_t *px, size_t n, uint8_t *out)
{
    size_t o = 0, i = 0;
    while (i < n) {
        size_t run = 1;
        while (i + run < n && run < 128 && px[i + run] == px[i]) {
            run++;
        }
        if (run >= 2) {
            out[o++] = (uint8_t)(0x80 | (run - 1));
            out[o++] = (uint8_t)(px[i] & 0xFF);
            out[o++] = (uint8_t)(px[i] >> 8);
            i += run;
            continue;
        }
        size_t lit = 1;
        while (i + lit < n && lit < 128 && !(i + lit + 1 < n && px[i + lit] == px[i + lit + 1])) {
            lit++;
        }
        out[o++] = (uint8_t)(lit - 1);
        for (size_t k = 0; k < lit; ++k) {
            out[o++] = (uint8_t)(px[i + k] & 0xFF);
            out[o++] = (uint8_t)(px[i + k] >> 8);
        }
        i += lit;
    }
    return o;
}

static size_t b64_encode(const uint8_t *in, size_t n, char *out)
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) {
            v |= (uint32_t)in[i + 1] << 8;
        }
        if (i + 2 < n) {
            v |= in[i + 2];
        }
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = i + 1 < n ? tbl[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? tbl[v & 63] : '=';
    }
    return o;
}

static uint32_t fnv1a(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

/* Write in small chunks with a timeout; false means nobody is reading. */
static bool usb_write_all(const char *p, size_t n)
{
    while (n) {
        size_t chunk = n > 512 ? 512 : n;
        if (usb_serial_jtag_write_bytes(p, chunk, pdMS_TO_TICKS(300)) <= 0) {
            return false;
        }
        p += chunk;
        n -= chunk;
        mirror_bytes += chunk;
    }
    return true;
}

static void mirror_send(const lv_area_t *area, const uint16_t *px)
{
    if (!usb_serial_jtag_is_connected()) {
        app_mirror_set_active(false);
        return;
    }
    uint8_t *rle_buf = mirror_buffers->rle;
    char *line_buf = mirror_buffers->line;
    int32_t w = lv_area_get_width(area);
    for (int32_t y = area->y1; y <= area->y2; y += MIRROR_ROWS) {
        int32_t y2 = y + MIRROR_ROWS - 1 > area->y2 ? area->y2 : y + MIRROR_ROWS - 1;
        size_t n = (size_t)w * (size_t)(y2 - y + 1);
        size_t rl = rle_encode(px + (size_t)(y - area->y1) * w, n, rle_buf);
        int h = snprintf(line_buf, 64, "@F %d %d %d %d %08x ", (int)area->x1, (int)y,
                         (int)area->x2, (int)y2, (unsigned)fnv1a(rle_buf, rl));
        size_t len = (size_t)h + b64_encode(rle_buf, rl, line_buf + h);
        line_buf[len++] = '\n';
        if (!usb_write_all(line_buf, len)) {
            app_mirror_set_active(false); /* the Mac stopped reading */
            printf("dash: mirror stopped (host not reading)\n");
            return;
        }
    }
}

static void headless_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    flushes++;
    flush_px += (uint32_t)lv_area_get_size(area);
    if (app_mirror_active()) {
        mirror_send(area, (const uint16_t *)px);
    }
    lv_display_flush_ready(disp);
}

static void lcd_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    flushes++;
    flush_px += (uint32_t)lv_area_get_size(area);
    if (app_mirror_active()) {
        mirror_send(area, (const uint16_t *)px); /* before app_lcd_draw byte-swaps it */
    }
    if (!app_lcd_draw(area->x1, area->y1, area->x2, area->y2, (uint16_t *)px)) {
        lv_display_flush_ready(disp); /* nothing queued, so LVGL won't wait */
    }
}

static void lcd_flush_wait(lv_display_t *disp)
{
    (void)disp;
    app_lcd_wait();
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    static bool ft_last; /* the last press came from the real screen */
    static int fx, fy;
    int x, y;
    bool pressed;
    /* mirror window first: one queued event per read, so LVGL sees every press/move/release */
    app_touch_get(&x, &y, &pressed);
    if (pressed) {
        ft_last = false;
    } else if (app_lcd_touch(&fx, &fy)) { /* then the FT6336 */
        ft_last = true;
        pressed = true;
        x = fx;
        y = fy;
    } else if (ft_last) { /* release where the finger was */
        x = fx;
        y = fy;
    }
    data->point.x = x;
    data->point.y = y;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static lv_display_t *display_create(void)
{
    lv_display_t *disp = lv_display_create(DASH_UI_W, DASH_UI_H);
    size_t bytes = DASH_UI_W * LCD_BUF_LINES * 2;
    void *b1 = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    void *b2 = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    lv_display_set_buffers(disp, b1, b2, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    if (app_lcd_init()) {
        lv_display_set_flush_cb(disp, lcd_flush);
        lv_display_set_flush_wait_cb(disp, lcd_flush_wait);
    } else {
        lv_display_set_flush_cb(disp, headless_flush);
    }
    /* Touch: the FT6336 plus clicks from the mirror window. */
    lv_indev_t *touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, touch_read);
    lv_indev_set_display(touch, disp);
    return disp;
}

static void save_lang(dash_lang_t lang)
{
    app_nvs_set_u32("dash", "lang", (uint32_t)lang);
}

static void save_pomo(int count, int minutes, int yday)
{
    app_nvs_set_u32("dash", "pomo_n", (uint32_t)count);
    app_nvs_set_u32("dash", "pomo_min", (uint32_t)minutes);
    app_nvs_set_u32("dash", "pomo_day", (uint32_t)yday);
    dash_pomo_day_t week[DASH_DAYS]; /* for the weekly report */
    dash_ui_pomo_week(week);
    app_nvs_set_blob("dash", "pomo_wk", week, sizeof(week));
}

static void save_pomo_duration(int minutes)
{
    app_nvs_set_u32("dash", "pomo_focus", (uint32_t)minutes);
}

/* Arcade: the fish game's best score (NVS dash/fish_best). */
static uint32_t saved_best;

static void save_arcade(uint32_t best)
{
    if (best != saved_best && app_nvs_set_u32("dash", "fish_best", best) == ESP_OK) saved_best = best;
}

/* Control center: speaker volume and the global mute (NVS dash/sfx_vol, dash/sfx_mute; the
 * arcade's mute switch became this one), screen brightness (NVS dash/lcd_bl, as LCD bl). */
static uint32_t saved_vol = 50, saved_mute, saved_bl = 100;
static int shown_bl; /* what the panel shows, to follow LCD bl from the serial port */

static void volume_changed(int volume, bool muted, bool commit)
{
    app_ext_set_volume(muted ? 0 : volume);
    if (!commit) return;
    if ((uint32_t)volume != saved_vol && app_nvs_set_u32("dash", "sfx_vol", (uint32_t)volume) == ESP_OK) {
        saved_vol = (uint32_t)volume;
    }
    if ((uint32_t)muted != saved_mute && app_nvs_set_u32("dash", "sfx_mute", muted) == ESP_OK) saved_mute = muted;
    /* Hear the new level; asked for by hand, so even at night. */
    if (!muted && volume > 0) app_ext_play_sfx(DASH_SFX_TICK);
}

/* Focus (control center): quiet / sleep and the automatic sleep window (NVS blob dash/focus).
 * The copy here feeds the DASH status line on the serial task, so it changes under the lock. */
static dash_focus_state_t saved_focus;
static bool focus_screen_off;
static uint32_t saved_clock_style;

static void save_clock_style(int style)
{
    uint32_t v = (uint32_t)dash_clock_style_clamp(style);
    if (v != saved_clock_style && app_nvs_set_u32("dash", "clock_style", v) == ESP_OK) {
        saved_clock_style = v;
    }
}

static void save_focus(const dash_focus_state_t *f)
{
    app_lock();
    saved_focus = *f;
    app_unlock(false);
    app_nvs_set_blob("dash", "focus", f, sizeof(*f));
}

void app_focus_status(int *mode, int *from_min, int *to_min, bool *screen_off)
{
    dash_state_t *st = app_lock();
    *mode = st->focus;
    *from_min = saved_focus.from_min;
    *to_min = saved_focus.to_min;
    *screen_off = focus_screen_off;
    app_unlock(false);
}

static void brightness_changed(int percent, bool commit)
{
    app_lcd_set_backlight(percent);
    shown_bl = percent;
    if (commit && (uint32_t)percent != saved_bl && app_nvs_set_u32("dash", "lcd_bl", (uint32_t)percent) == ESP_OK) {
        saved_bl = (uint32_t)percent;
    }
}

static void play_sfx(dash_sfx_t sfx)
{
    app_ext_play_sfx(sfx);
}

/* SIGN / WHEEL / COVER from the serial port */
static void apply_ui_request(const char *line)
{
    static const char *const modes[] = {"off", "dnd", "onair", "brb", "sleep"};
    if (!strncmp(line, "SIGN custom ", 12)) {
        dash_ui_sign_set(DASH_SIGN_CUSTOM, line + 12);
    } else if (!strncmp(line, "SIGN ", 5)) {
        for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
            if (!strcmp(line + 5, modes[i])) dash_ui_sign_set((dash_sign_mode_t)i, NULL);
        }
    } else if (!strncmp(line, "WHEEL ", 6)) {
        int n = dash_ui_wheel_set_custom(line + 6);
        printf("dash: wheel options=%d\n", n);
    } else if (!strcmp(line, "COVER demo") || !strcmp(line, "COVER off")) {
        dash_ui_debug_cover(line[6] == 'd');
    } else if (!strncmp(line, "VOL ", 4)) {
        bool muted;
        int volume = dash_ui_get_volume(&muted);
        if (!strcmp(line + 4, "mute")) dash_ui_set_volume(volume, true);
        else if (!strcmp(line + 4, "unmute")) dash_ui_set_volume(volume ? volume : 50, false);
        else dash_ui_set_volume(atoi(line + 4), false);
    } else if (!strcmp(line, "CC open") || !strcmp(line, "CC close")) {
        dash_ui_cc_show(line[3] == 'o');
    } else if (!strncmp(line, "FOCUS ", 6)) {
        const char *v = line + 6;
        dash_ui_focus_choose(!strcmp(v, "quiet") ? DASH_FOCUS_QUIET : !strcmp(v, "sleep") ? DASH_FOCUS_SLEEP
                                                                                          : DASH_FOCUS_OFF);
    } else if (!strncmp(line, "SLEEP ", 6)) {
        int h0, m0, h1, m1;
        if (!strcmp(line + 6, "off")) dash_ui_set_sleep_window(0, 0);
        else if (sscanf(line + 6, "%d:%d-%d:%d", &h0, &m0, &h1, &m1) == 4) {
            dash_ui_set_sleep_window(h0 * 60 + m0, h1 * 60 + m1);
        }
    } else if (!strncmp(line, "CLKFACE ", 8)) {
        const char *v = line + 8;
        if (!strcmp(v, "off")) {
            dash_ui_clock_close();
        } else if (!strcmp(v, "on")) {
            dash_ui_clock_open();
        } else if (!strcmp(v, "next") || !strcmp(v, "prev")) {
            if (!dash_ui_clock_is_open()) dash_ui_clock_open();
            dash_ui_clock_step(!strcmp(v, "next") ? 1 : -1);
        } else if (v[0] >= '0' && v[0] <= '9' && !v[1]) {
            dash_ui_clock_set_style(v[0] - '0');
            dash_ui_clock_open();
        }
    }
}

/* Kiki's diary: 0 = none pending, 1 = daily, 2 = weekly (CAT diary [week]) */
static int diary_forced;
static uint32_t diary_day; /* dash_local_day() of the last diary (NVS dash/diary_day) */

static void write_diary(const dash_state_t *st, int64_t now, bool weekly)
{
    static dash_muse_msg_t m; /* ~300 B, keep it off the task stack */
    dash_ui_diary_msg(st, now, weekly, &m);
    dash_state_t *s = app_lock();
    dash_msg_push(s, (dash_msg_src_t)m.src, (dash_msg_kind_t)m.kind, m.project, m.text, now);
    app_unlock(true); /* the next loop shows it like an agent push, without the LED */
    printf("dash: diary %s bytes=%u\n", weekly ? "week" : "day", (unsigned)strlen(m.text));
}

/* "CAT ..." from the serial port: force Kiki into a state for testing */
static void apply_cat_request(const char *a)
{
    int n;
    char name[40];
    if (sscanf(a, "act %d", &n) == 1) {
        dash_ui_debug_activity(n);
    } else if (sscanf(a, "react %d", &n) == 1) {
        dash_ui_debug_react(n);
    } else if (sscanf(a, "look %39[^\n]", name) == 1) {
        dash_ui_debug_look(name);
    } else if (!strcmp(a, "night on")) {
        dash_ui_debug_night(1);
    } else if (!strcmp(a, "night off")) {
        dash_ui_debug_night(0);
    } else if (sscanf(a, "time %d", &n) == 1) {
        dash_ui_debug_time_offset((int64_t)n * 3600);
    } else if (!strcmp(a, "pomo")) {
        dash_ui_pomo_toggle();
    } else if (!strcmp(a, "flight")) {
        dash_ui_debug_flyover();
    } else if (!strcmp(a, "diary")) {
        diary_forced = 1;
    } else if (!strcmp(a, "diary week")) {
        diary_forced = 2;
    } else if (!strcmp(a, "auto")) {
        dash_ui_debug_activity(-1);
        dash_ui_debug_night(-1);
        dash_ui_debug_look("auto");
        dash_ui_debug_time_offset(0);
    }
}

void ui_task(void *arg)
{
    /* settings live in campus_nvs, which the campus task mounts during start-up */
    for (int i = 0; i < 50 && !campus_net_storage_ready(); ++i) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    uint32_t lang = DASH_LANG_ZH;
    app_nvs_get_u32("dash", "lang", &lang);

    app_ota_ui_startup("ui_display_init");
    lv_init();
    lv_tick_set_cb(tick_ms);
    lv_display_t *disp = display_create();
    uint32_t pn = 0, pm = 0, pd = 0;
    app_nvs_get_u32("dash", "pomo_n", &pn);
    app_nvs_get_u32("dash", "pomo_min", &pm);
    app_nvs_get_u32("dash", "pomo_day", &pd);
    dash_ui_pomo_restore((int)pn, (int)pm, (int)pd);
    uint32_t focus = 25;
    app_nvs_get_u32("dash", "pomo_focus", &focus);
    dash_ui_pomo_duration_restore(focus <= 60 ? (int)focus : 25);
    dash_ui_set_pomo_duration_cb(save_pomo_duration);
    dash_pomo_day_t week[DASH_DAYS];
    size_t week_len = sizeof(week);
    if (app_nvs_get_blob("dash", "pomo_wk", week, &week_len) == ESP_OK && week_len == sizeof(week)) {
        dash_ui_pomo_week_restore(week);
    }
    app_nvs_get_u32("dash", "diary_day", &diary_day);
    app_nvs_get_u32("dash", "fish_best", &saved_best);
    dash_ui_arcade_restore(saved_best);
    dash_ui_set_arcade_save_cb(save_arcade);
    dash_ui_set_sfx_cb(play_sfx);
    app_nvs_get_u32("dash", "sfx_vol", &saved_vol);
    app_nvs_get_u32("dash", "sfx_mute", &saved_mute);
    saved_vol = saved_vol > 100 ? 50 : saved_vol;
    saved_bl = (uint32_t)app_lcd_get_backlight(); /* display_create() read dash/lcd_bl */
    shown_bl = (int)saved_bl;
    dash_ui_levels_restore((int)saved_bl, (int)saved_vol, saved_mute != 0);
    app_ext_set_volume(saved_mute ? 0 : (int)saved_vol);
    dash_ui_set_volume_cb(volume_changed);
    dash_ui_set_brightness_cb(brightness_changed);
    {
        dash_focus_state_t f;
        size_t len = sizeof(f);
        bool ok = app_nvs_get_blob("dash", "focus", &f, &len) == ESP_OK && len == sizeof(f) && dash_focus_valid(&f);
        if (!ok) dash_focus_init(&f); /* 02:00-06:00 automatic sleep */
        saved_focus = f;
        dash_ui_focus_restore(&f);
        dash_ui_set_focus_cb(save_focus);
    }
    app_nvs_get_u32("dash", "clock_style", &saved_clock_style);
    saved_clock_style = (uint32_t)dash_clock_style_clamp((int)saved_clock_style);
    dash_ui_clock_style_restore((int)saved_clock_style);
    dash_ui_set_clock_style_cb(save_clock_style);
    {
        static char text[DASH_WHEEL_TEXT]; /* also holds the sign text; read once at start */
        if (app_nvs_get_str("dash", "wheel", text, sizeof(text)) == ESP_OK) dash_ui_wheel_set_custom(text);
        if (app_nvs_get_str("dash", "sign_text", text, DASH_SIGN_TEXT) == ESP_OK) {
            dash_ui_sign_set(DASH_SIGN_OFF, text);
        }
    }
    dash_ui_set_pomo_cb(save_pomo);
    dash_ui_set_mi_cb(app_request_mi); /* taps on the 米家 page; the fetch task sends them */
    dash_ui_set_player_cb(app_player_request);
    dash_ui_set_calendar_cb(app_request_calendar);
    dash_ui_set_action_cb(app_request_action);
    dash_ui_set_wifi_cb(app_wifi_request);
    /* malloc keeps blocks up to 4 KiB internal; a 32x32 icon is exactly that. */
    dash_ui_set_pixel_alloc(app_malloc_prefer_psram, heap_caps_free);
    app_ota_ui_startup("ui_build");
    dash_ui_create(disp, lang == DASH_LANG_EN ? DASH_LANG_EN : DASH_LANG_ZH);
    dash_ui_set_lang_cb(save_lang);
    app_ota_ui_startup("ui_first_frame");
    lv_refr_now(disp);      /* draw the first frame while the backlight is still off */
    app_lcd_backlight_on(); /* so the panel's power-on noise never shows */
    printf("dash: ui ready lang=%s heap=%u\n", lang == DASH_LANG_EN ? "en" : "zh",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    /* This private UI snapshot never feeds DMA. Keep the long-lived copy in
     * PSRAM so pages and language rebuilds leave internal RAM for LVGL/Wi-Fi. */
    struct {
        dash_state_t state;
        app_action_reply_t action;
    } *snapshot = app_malloc_prefer_psram(sizeof(*snapshot));
    if (!snapshot) {
        app_ota_ui_startup("ui_snapshot_alloc");
        printf("dash: cannot allocate UI snapshot\n");
        vTaskDelete(NULL);
        return;
    }
    dash_state_t *local = &snapshot->state;
    app_ota_ui_startup("ui_first_update");
    static dash_event_cursor_t cursor;
    static dash_proxy_cursor_t proxy_cursor;
    int64_t next_proxy_notice = 0;
    uint32_t muse_seen = 0;
    int64_t next_update = 0, next_spectrum = 0, next_stats = 30000;
    uint32_t busy_max = 0, busy_total = 0;

    for (;;) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        bool mirror_on;
        if (app_mirror_take_request(&mirror_on)) {
            if (mirror_on && !mirror_buffers) {
                /* The USB driver copies these bytes into its own TX ring. */
                mirror_buffers = app_malloc_prefer_psram(sizeof(*mirror_buffers));
                if (!mirror_buffers) printf("dash: cannot allocate USB mirror buffers\n");
            }
            bool active = mirror_on && mirror_buffers;
            app_mirror_set_active(active);
            if (active) { /* send one complete frame */
                lv_obj_invalidate(lv_screen_active());
                lv_obj_invalidate(lv_layer_top());
            }
        }
        if (app_lcd_poll()) { /* LCD settings changed: redraw with the new orientation/colours */
            lv_obj_invalidate(lv_screen_active());
            lv_obj_invalidate(lv_layer_top());
        }
        if (dash_ui_screen_off() != focus_screen_off) { /* sleep: backlight off, the brightness kept */
            focus_screen_off = !focus_screen_off;
            app_lcd_set_blank(focus_screen_off);
            printf("dash: screen %s (sleep)\n", focus_screen_off ? "off" : "on");
        }
        if (app_lcd_get_backlight() != shown_bl) { /* LCD bl / reset over serial (already saved) */
            shown_bl = app_lcd_get_backlight();
            saved_bl = (uint32_t)shown_bl;
            dash_ui_set_brightness(shown_bl);
        }
        char cat_req[64];
        if (app_take_cat_request(cat_req, sizeof(cat_req))) {
            apply_cat_request(cat_req);
        }
        static char ui_req[300];
        if (app_take_ui_request(ui_req, sizeof(ui_req))) {
            apply_ui_request(ui_req);
            next_update = 0; /* the LED follows a new sign at once */
        }
        char cover_id[DASH_COVER_ID_LEN + 1];
        uint16_t *cover_px;
        if (app_cover_take(cover_id, &cover_px)) {
            dash_ui_set_cover(cover_id, cover_px, heap_caps_free); /* the UI owns it now */
        }
        int knob_ev, knob_steps;
        uint32_t knob_at;
        while (app_knob_take(&knob_ev, &knob_steps, &knob_at)) {
            dash_ui_knob_at((dash_knob_ev_t)knob_ev, knob_steps, knob_at);
        }
        dash_lang_t req;
        if (app_take_lang_request(&req)) {
            dash_ui_set_lang(req);
            save_lang(req);
            next_update = 0;
        }
        if (app_take_dirty() || now_ms >= next_update) {
            dash_state_t *st = app_lock();
            *local = *st;
            app_unlock(false);
            int64_t now = time(NULL);
            dash_ui_update(local, now);
            app_action_reply_t *reply = &snapshot->action;
            if (app_take_action_reply(reply)) {
                dash_ui_action_reply(reply->seq, reply->ok ? &reply->page : NULL);
            }
            if (local->muse_seq != muse_seen && local->muse_count) {
                if (local->muse[0].src == DASH_SRC_MUSE) {
                    dash_ui_show_muse(local->muse[0].text, local->muse[0].ts, 6000);
                } else {
                    dash_ui_show_agent(&local->muse[0], local->muse[0].src == DASH_SRC_KIKI ? 15000 : 6000);
                }
            }
            muse_seen = local->muse_seq;
            dash_event_t fresh[DASH_MAX_EVENTS];
            int n = dash_events_take_new(&cursor, local, fresh, DASH_MAX_EVENTS);
            const dash_event_t *last = NULL;
            for (int i = 0; i < n; ++i) {
                static dash_muse_msg_t m; /* ~300 B, keep it off the task stack */
                if (dash_ui_mi_event_msg(local, &fresh[i], &m)) {
                    app_agent_arrived(&m, now); /* mailbox + Kiki + LED, like an agent push */
                } else {
                    last = &fresh[i];
                }
                printf("dash: event kind=%d subject=%s\n", (int)fresh[i].kind, fresh[i].subject);
            }
            if (last) {
                dash_ui_on_event(last);
                if (last->level == DASH_EVT_SUCCESS) {
                    app_lock();
                    app_led_timers_locked()->success_until_ms = now_ms + 5000;
                    app_unlock(false);
                }
            }
            static dash_proxy_event_t proxy_event;
            /* A burst may contain a failure and recovery in one poll. Give each message
             * a turn in the existing newest-message popup and LED path. */
            if (now_ms >= next_proxy_notice &&
                dash_proxy_take_new(&proxy_cursor, &local->proxy, now, &proxy_event, 1)) {
                static dash_muse_msg_t msg;
                if (dash_ui_proxy_event_msg(&proxy_event, &msg)) app_agent_arrived(&msg, msg.ts);
                next_proxy_notice = now_ms + 6000;
                printf("dash: proxy event kind=%u lvl=%u\n", (unsigned)proxy_event.kind, (unsigned)proxy_event.level);
            }
            next_update = now_ms + 1000;
            /* The UI stack's high-water mark, logged whenever it reaches a new low. */
            static UBaseType_t stack_low = UINT32_MAX;
            UBaseType_t stack_free = uxTaskGetStackHighWaterMark(NULL);
            if (stack_free < stack_low) {
                stack_low = stack_free;
                printf("dash: ui stack low free=%u\n", (unsigned)stack_free);
            }

            /* Kiki's diary at 23:00 (weekly report on Sundays), once the hub has answered */
            dash_diary_t due = local->clock_valid ? dash_diary_due(now, (int32_t)diary_day) : DASH_DIARY_NONE;
            bool hub_ready = local->have_hub || local->fetch_failures >= DASH_OFFLINE_AFTER_FAILS;
            if (diary_forced || (due != DASH_DIARY_NONE && hub_ready)) {
                write_diary(local, now, diary_forced ? diary_forced == 2 : due == DASH_DIARY_WEEK);
                if (!diary_forced) {
                    diary_day = (uint32_t)dash_local_day(now);
                    app_nvs_set_u32("dash", "diary_day", diary_day);
                }
                diary_forced = 0;
            }

            /* let the LED task follow night mode and the pomodoro */
            bool night;
            uint8_t phase, pct;
            dash_ui_get_status(&night, &phase, &pct);
            dash_state_t *s2 = app_lock();
            s2->night = night;
            s2->pomo_phase = phase;
            s2->pomo_percent = pct;
            s2->sign_mode = (uint8_t)dash_ui_get_sign();
            s2->focus = (uint8_t)dash_ui_get_focus();
            app_unlock(false);

            bool sit_demo;
            if (dash_ui_sit_ready() && app_sit_take_reminder(&sit_demo)) {
                dash_ui_show_sit(sit_demo);
            }
            dash_sit_status_t sit_status;
            app_sit_get_status(&sit_status);
            dash_ui_set_sit_status(&sit_status);
            dash_wifi_status_t wifi_status;
            app_wifi_get_status(&wifi_status);
            dash_ui_set_wifi_status(&wifi_status);
        }
        if (now_ms >= next_spectrum) {
            app_spectrum_view(dash_ui_spectrum_active(), !focus_screen_off && shown_bl > 0);
            static dash_spectrum_t last;
            dash_spectrum_t spectrum;
            app_spectrum_get(&spectrum);
            if (spectrum.seq != last.seq || spectrum.sweep_ch != last.sweep_ch ||
                spectrum.home_ch != last.home_ch) {
                dash_ui_set_spectrum(&spectrum);
                last = spectrum;
            }
            next_spectrum = now_ms + 100;
        }

        int64_t t0 = esp_timer_get_time();
        uint32_t wait = lv_timer_handler();
        app_ota_ui_tick();
        static uint8_t ota_shown;
        uint8_t ota_number = dash_ui_ota_countdown_visible();
        if (ota_number != ota_shown) {
            lv_refr_now(disp);
            ota_shown = ota_number;
            app_ota_ui_presented(ota_number);
        }
        uint32_t busy = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        busy_total += busy;
        if (busy > busy_max) {
            busy_max = busy;
        }
        if (now_ms >= next_stats) {
            printf("dash: ui flushes=%u px=%u busy_max_ms=%u busy_total_ms=%u mirror_kb=%u "
                   "heap=%u min_heap=%u\n",
                   (unsigned)flushes, (unsigned)flush_px, (unsigned)busy_max,
                   (unsigned)busy_total, (unsigned)(mirror_bytes / 1024),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
            app_perf_print_window();
            flushes = flush_px = busy_max = busy_total = mirror_bytes = 0;
            next_stats = now_ms + 60000;
        }
        if (wait < 10) { /* FreeRTOS tick is 10 ms; shorter delays would round to 0 */
            wait = 10;
        } else if (wait > 30) {
            wait = 30;
        }
        vTaskDelay(pdMS_TO_TICKS(wait));
    }
}
