/* Control center: a swipe down on Kiki's room. Two iOS-style level bars (screen brightness,
 * speaker volume) and the global mute, drawn on the screen below the top bar, so popups,
 * toasts and the OTA screen (lv_layer_top) stay above it. The levels live here while it is
 * closed; the arcade's speaker button shares the mute. */
#pragma once

#include "dash_ui.h"

#define DASH_CC_BRIGHTNESS_MIN 10 /* never dark enough to lose the screen */
#define DASH_CC_VOLUME_DEFAULT 50 /* the extension's original loudness */

void dash_cc_ui_open(lv_obj_t *scr, bool anim);
void dash_cc_ui_close(bool anim);
bool dash_cc_ui_is_open(void);
/* Forget objects deleted with their screen (language rebuild): reports whether it was open. */
bool dash_cc_ui_destroy(void);
void dash_cc_ui_update(const dash_state_t *st); /* speaker link */
/* Knob: turn = volume, press + turn = brightness (5 % per step). */
void dash_cc_ui_turn(int steps, bool brightness);

void dash_cc_ui_set_volume_cb(dash_ui_volume_cb_t cb);
void dash_cc_ui_set_brightness_cb(dash_ui_brightness_cb_t cb);
void dash_cc_ui_restore(int brightness, int volume, bool muted); /* no callbacks */
void dash_cc_ui_set_brightness(int percent);                     /* display only */
void dash_cc_ui_set_volume(int volume, bool muted);              /* reported as a commit */
int dash_cc_ui_volume(bool *muted); /* the level kept while muted */
bool dash_cc_ui_audible(void);      /* not muted and above 0 */
void dash_cc_ui_toggle_mute(void);
