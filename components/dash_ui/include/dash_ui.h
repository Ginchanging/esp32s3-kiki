/*
 * Desk dashboard UI (240x320 portrait) starring Kiki the pixel cat.
 * Pure LVGL: the same code runs in the macOS simulator and on the ESP32-S3.
 * Call everything from the LVGL thread.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "dash_model.h"
#include "dash_actions.h"
#include "dash_arcade.h"
#include "dash_clock.h"
#include "dash_sit.h"
#include "dash_spectrum.h"
#include "dash_wifi.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DASH_UI_W 240
#define DASH_UI_H 320
typedef enum {
    DASH_PAGE_ROOM, DASH_PAGE_GITHUB, DASH_PAGE_SERVERS, DASH_PAGE_TOOLS,
    DASH_PAGE_MAIL, DASH_PAGE_MI, DASH_PAGE_FLIGHTS, DASH_PAGE_PROXY, DASH_UI_PAGES,
} dash_page_t;

/* Menu order: a 2x4 grid, left to right, top to bottom. */
typedef enum {
    DASH_TOOL_NONE, DASH_TOOL_POMODORO, DASH_TOOL_CALENDAR, DASH_TOOL_SIT, DASH_TOOL_HEALTH,
    DASH_TOOL_ARCADE, DASH_TOOL_SIGN, DASH_TOOL_MUSIC, DASH_TOOL_WIFI, DASH_TOOL_COUNT,
} dash_tool_t;

typedef void (*dash_ui_lang_cb_t)(dash_lang_t lang);
typedef void (*dash_ui_pomo_cb_t)(int count, int minutes, int yday);
typedef void (*dash_ui_pomo_duration_cb_t)(int minutes);
/* Mi Home control request from a tap: on = 0/1 (-1 keep), bri = 1..100 (-1 keep). The app sends it
 * to the hub; the card shows "..." until the device state follows, or "failed" after 12 s. */
typedef void (*dash_ui_mi_cb_t)(const char *dev, int on, int bri);
typedef void (*dash_ui_calendar_cb_t)(int32_t day, uint16_t offset);
typedef uint32_t (*dash_ui_action_cb_t)(const dash_action_query_t *query); /* NULL cancels */
typedef bool (*dash_ui_wifi_cb_t)(bool direct);
/* UI sounds that pass the mute, night and Focus settings. */
typedef void (*dash_ui_sfx_cb_t)(dash_sfx_t sfx);
/* The fish game's best score changed: persist it. */
typedef void (*dash_ui_arcade_save_cb_t)(uint32_t fish_best);
/* Control center (swipe down on the room). Speaker volume 0..100 % (50 = the extension's original
 * loudness) and the global mute, which the arcade's speaker button shares. Called on every step
 * while dragging or turning; commit = the change settled: persist it and play a short preview. */
typedef void (*dash_ui_volume_cb_t)(int volume, bool muted, bool commit);
/* Screen brightness 10..100 %: apply it live; commit = persist it. */
typedef void (*dash_ui_brightness_cb_t)(int percent, bool commit);
/* Focus (control center): the stored choice and sleep window changed; persist the state. */
typedef void (*dash_ui_focus_cb_t)(const dash_focus_state_t *focus);
/* Clock mode (control center > Focus > Clock): the chosen style changed; persist it. */
typedef void (*dash_ui_clock_style_cb_t)(int style);
/* Kiki's records: play / pause / skip on the extension's speaker (dash_player_action_t); track =
 * library index for DASH_PLAYER_PLAY, else -1. The app answers through dash_state_t.player. */
typedef void (*dash_ui_player_cb_t)(dash_player_action_t action, int track);

/* Allocator for pixel-art image buffers; call before dash_ui_create(). The CPU only reads
 * them while blending, so the board keeps even small ones out of internal RAM. */
void dash_ui_set_pixel_alloc(void *(*alloc)(size_t bytes), void (*release)(void *ptr));
void dash_ui_create(lv_display_t *disp, dash_lang_t lang);
/* Double-tap on any page (not on a button) -> Kiki's room. dash_ui_create() attaches every
 * pointer device that already exists; call this for one created afterwards. */
void dash_ui_attach_indev(lv_indev_t *indev);

/* Refresh every widget from *st. Call about once a second and after changes. */
void dash_ui_update(const dash_state_t *st, int64_t now_utc);
/* Main UI task acknowledges this number only after a completed display refresh. */
uint8_t dash_ui_ota_countdown_visible(void);

/* A new hub event: Kiki reacts; a popup appears when Kiki is not on screen. */
void dash_ui_on_event(const dash_event_t *e);
void dash_ui_show_event(const dash_event_t *e, uint32_t ms); /* = dash_ui_on_event */
/* A Muse alert: Kiki holds up a sign and the message pops up. */
void dash_ui_show_muse(const char *utf8, int64_t ts, uint32_t ms);
/* A labelled mailbox notice. Kiki reacts to the source and message kind. */
void dash_ui_show_agent(const dash_muse_msg_t *m, uint32_t ms);

void dash_ui_set_lang(dash_lang_t lang); /* rebuilds the screen */
dash_lang_t dash_ui_get_lang(void);
void dash_ui_set_lang_cb(dash_ui_lang_cb_t cb); /* called when the user taps the switch */

void dash_ui_set_page(int page, bool anim);
/* Next/previous page(s); wraps around (the first page's "previous" is the last page). */
void dash_ui_step_page(int delta);
int dash_ui_get_page(void);
/* Open a child of Tools directly, for the wall calendar and simulator. */
void dash_ui_open_tool(dash_tool_t tool);
dash_tool_t dash_ui_get_tool(void);

/* Pomodoro: configurable 15..60 min focus (default 25), fixed 5 min break. */
void dash_ui_set_pomo_cb(dash_ui_pomo_cb_t cb);
void dash_ui_pomo_restore(int count, int minutes, int yday);
void dash_ui_pomo_toggle(void); /* start / pause / resume */
void dash_ui_set_pomo_duration_cb(dash_ui_pomo_duration_cb_t cb);
void dash_ui_pomo_duration_restore(int minutes); /* invalid values -> 25; next session only */

/* Mi Home */
void dash_ui_set_mi_cb(dash_ui_mi_cb_t cb);
/* Read-only calendar requests; the callback queues work outside the LVGL task. */
void dash_ui_set_calendar_cb(dash_ui_calendar_cb_t cb);
void dash_ui_set_action_cb(dash_ui_action_cb_t cb);
void dash_ui_set_wifi_cb(dash_ui_wifi_cb_t cb);
void dash_ui_set_wifi_status(const dash_wifi_status_t *status);
void dash_ui_open_spectrum(void); /* from the Wi-Fi tool */
bool dash_ui_spectrum_active(void);
void dash_ui_set_spectrum(const dash_spectrum_t *spectrum);
/* Invoke on the UI task; NULL means the requested detail is unavailable. */
void dash_ui_action_reply(uint32_t seq, const dash_action_page_t *page);
/* A DASH_EVK_MI_DONE event -> a mailbox message in the current language (false for other events). */
bool dash_ui_mi_event_msg(const dash_state_t *st, const dash_event_t *e, dash_muse_msg_t *out);
bool dash_ui_proxy_event_msg(const dash_proxy_event_t *e, dash_muse_msg_t *out);
void dash_ui_proxy_set_tab(int tab);

/* Pomodoro totals of the last 7 days (for the weekly report); the app keeps them in NVS. */
void dash_ui_pomo_week(dash_pomo_day_t out[DASH_DAYS]);
void dash_ui_pomo_week_restore(const dash_pomo_day_t in[DASH_DAYS]);

/* Kiki's diary (weekly = Sunday's weekly report) as a mailbox message in the current language.
 * The app decides when (dash_diary_due), pushes it into the mailbox and shows it with
 * dash_ui_show_agent(). Counts come from st->days, pomodoros from the week above. */
void dash_ui_diary_msg(const dash_state_t *st, int64_t now, bool weekly, dash_muse_msg_t *out);

/* Extension hotspot alert in the current language. away = a device was turned away to keep
 * the main board's place; otherwise a device joined for the first time. who = name or MAC,
 * count = devices on the hotspot now. Shown like an agent push (dash_ui_show_agent). */
void dash_ui_hotspot_msg(bool away, const char *who, unsigned count, int64_t now, dash_muse_msg_t *out);

/* Rotary knob (EC11). TURN and single CLICK follow the page; three quick CLICKs go home.
 * HOLD_TURN always pages. LONG toggles pomodoro on release if there was no rotation. */
typedef enum {
    DASH_KNOB_TURN = 0,
    DASH_KNOB_HOLD_TURN,
    DASH_KNOB_RELEASE,
    DASH_KNOB_CLICK,
    DASH_KNOB_LONG,
} dash_knob_ev_t;
void dash_ui_knob(dash_knob_ev_t ev, int steps);
/* Capture time uses the same monotonic millisecond clock as LVGL, including wraparound. */
void dash_ui_knob_at(dash_knob_ev_t ev, int steps, uint32_t at_ms);

/* What the status LED should know about. */
void dash_ui_get_status(bool *night, uint8_t *pomo_phase, uint8_t *pomo_percent);
/* The full-screen status sign shown now (DASH_SIGN_OFF when none). */
dash_sign_mode_t dash_ui_get_sign(void);
/* Shows a status sign full screen (opening Tools > Status), or closes it with DASH_SIGN_OFF.
 * custom: UTF-8 text for DASH_SIGN_CUSTOM (kept for later; NULL keeps the previous text). */
void dash_ui_sign_set(dash_sign_mode_t mode, const char *custom);

/* Arcade: sounds (silent while the control center's volume is muted or 0), the persisted best
 * score, and the custom decision wheel. */
void dash_ui_set_sfx_cb(dash_ui_sfx_cb_t cb);
void dash_ui_set_player_cb(dash_ui_player_cb_t cb);
void dash_ui_set_arcade_save_cb(dash_ui_arcade_save_cb_t cb);
void dash_ui_arcade_restore(uint32_t fish_best);

/* Control center: brightness and volume levels. restore sets them without callbacks. */
void dash_ui_set_volume_cb(dash_ui_volume_cb_t cb);
void dash_ui_set_brightness_cb(dash_ui_brightness_cb_t cb);
void dash_ui_levels_restore(int brightness, int volume, bool muted);
void dash_ui_set_brightness(int percent);      /* changed elsewhere (serial): display only */
void dash_ui_set_volume(int volume, bool muted); /* serial VOL: reported as a commit */
int dash_ui_get_volume(bool *muted);
/* Opens (on the room, never over a tool or an update) or closes the panel. */
void dash_ui_cc_show(bool open);
bool dash_ui_cc_is_open(void);

/* Focus: quiet (勿扰) holds back popups, flyovers, the desk reminder and LED flashes; sleep (睡眠)
 * also turns the screen off (a tap or the knob lights it for 30 s; the first touch only wakes
 * it). AI agent pushes that need you or failed still get through (sleep lights the screen).
 * Sleep starts by itself in a daily window (default 02:00-06:00); manual sleep ends there. */
void dash_ui_set_focus_cb(dash_ui_focus_cb_t cb);
void dash_ui_focus_restore(const dash_focus_state_t *focus); /* NULL or invalid -> defaults */
void dash_ui_focus_choose(dash_focus_t mode);
dash_focus_t dash_ui_get_focus(void); /* in force now; mirror it into dash_state_t.focus */
const dash_focus_state_t *dash_ui_get_focus_state(void);
bool dash_ui_set_sleep_window(int from_min, int to_min); /* local minutes; equal = no window */
/* The sleep screen is up: the app turns the backlight off. */
bool dash_ui_screen_off(void);
/* Full-screen clock mode (Focus > Clock): tap/click exits, swipe/knob cycles styles. */
void dash_ui_set_clock_style_cb(dash_ui_clock_style_cb_t cb);
void dash_ui_clock_style_restore(int style); /* no callback */
void dash_ui_clock_open(void);
void dash_ui_clock_close(void);
bool dash_ui_clock_is_open(void);
void dash_ui_clock_set_style(int style);
void dash_ui_clock_step(int delta);
int  dash_ui_clock_get_style(void);
/* Comma-separated UTF-8 options (2..8, each up to 23 bytes) for the wheel's custom set;
 * NULL or "" removes it. Returns the number of options kept (0 = removed/invalid). */
int dash_ui_wheel_set_custom(const char *csv);

/* Now Playing cover from the hub: a DASH_COVER_W x DASH_COVER_H RGB565 buffer (dash_cover.h)
 * whose ownership moves to the UI; release frees the previous one. NULL clears. */
void dash_ui_set_cover(const char *id, uint16_t *px, void (*release)(void *ptr));

/* Local desk break. Wait for ready before consuming the firmware's pending reminder. */
bool dash_ui_sit_ready(void);
void dash_ui_show_sit(bool demo);
void dash_ui_set_sit_status(const dash_sit_status_t *status);

/* Testing hooks (CAT serial command, simulator keys). -1 = automatic. */
void dash_ui_debug_activity(int activity);
void dash_ui_debug_night(int mode);
void dash_ui_debug_react(int reaction); /* dash_cat_react_t */
bool dash_ui_debug_look(const char *name);
void dash_ui_debug_time_offset(int64_t seconds); /* shift the routine clock */
void dash_ui_debug_flyover(void); /* explicitly labelled demo, no live event or LED side effects */
/* A cover labelled DEMO for whatever is playing (replaces the cached hub cover); false removes it. */
void dash_ui_debug_cover(bool on);

#ifdef __cplusplus
}
#endif
