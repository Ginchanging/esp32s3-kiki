/* Control center: a swipe down on Kiki's room. Now Playing, two iOS-style level bars (screen
 * brightness, speaker volume), the global mute, and Focus (quiet / sleep / status sign), drawn
 * on the screen below the top bar, so popups, toasts and the OTA screen (lv_layer_top) stay
 * above it. The levels and the focus state live here while it is closed; the arcade's speaker
 * button shares the mute. */
#pragma once

#include "dash_ui.h"

#define DASH_CC_BRIGHTNESS_MIN 10 /* never dark enough to lose the screen */
#define DASH_CC_VOLUME_DEFAULT 50 /* the extension's original loudness */

void dash_cc_ui_open(lv_obj_t *scr, bool anim);
void dash_cc_ui_close(bool anim);
bool dash_cc_ui_is_open(void);
void dash_cc_ui_hold_idle(bool hold); /* restart its idle countdown when uncovered */
/* Forget objects deleted with their screen (language rebuild): reports whether it was open. */
bool dash_cc_ui_destroy(void);
/* Speaker link, Now Playing, the clock for focus (expires what has run out). */
void dash_cc_ui_update(const dash_state_t *st, int64_t now);
/* Knob: turn = volume, press + turn = brightness (5 % per step); in the focus list a turn
 * moves between its rows. */
void dash_cc_ui_turn(int steps, bool brightness);
/* Knob click: picks the focused row in the focus list (true); false = close the panel. */
bool dash_cc_ui_click(void);

void dash_cc_ui_set_volume_cb(dash_ui_volume_cb_t cb);
void dash_cc_ui_set_brightness_cb(dash_ui_brightness_cb_t cb);
void dash_cc_ui_restore(int brightness, int volume, bool muted); /* no callbacks */
void dash_cc_ui_set_brightness(int percent);                     /* display only */
void dash_cc_ui_set_volume(int volume, bool muted);              /* reported as a commit */
int dash_cc_ui_volume(bool *muted); /* the level kept while muted */
bool dash_cc_ui_audible(void);      /* not muted and above 0 */
void dash_cc_ui_toggle_mute(void);

/* Focus. by_hand = chosen in the panel or over serial (sleep then blanks at once). */
typedef void (*dash_cc_focus_hook_t)(dash_focus_t mode, bool by_hand);
void dash_cc_ui_set_focus_hook(dash_cc_focus_hook_t hook); /* dash_ui.c: the sleep screen */
void dash_cc_ui_set_focus_cb(dash_ui_focus_cb_t cb);       /* the app: persist the state */
void dash_cc_ui_focus_restore(const dash_focus_state_t *f); /* invalid -> defaults */
const dash_focus_state_t *dash_cc_ui_focus_state(void);
dash_focus_t dash_cc_ui_focus(void); /* in force now */
void dash_cc_ui_focus_choose(dash_focus_t mode);
bool dash_cc_ui_set_sleep_window(int from_min, int to_min);
