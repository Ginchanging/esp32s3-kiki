/* Focus modes from the control center: quiet (勿扰: no popups or flashes, screen on) and sleep
 * (睡眠: screen off), plus a daily automatic sleep window in local time (UTC+8). Called
 * "quiet" in code because "DND" already names a status sign. Pure C, shared. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum { DASH_FOCUS_OFF = 0, DASH_FOCUS_QUIET, DASH_FOCUS_SLEEP, DASH_FOCUS_COUNT } dash_focus_t;

#define DASH_FOCUS_VERSION 1
#define DASH_FOCUS_FROM_DEFAULT 120 /* 02:00 */
#define DASH_FOCUS_TO_DEFAULT 360   /* 06:00 */

typedef struct {
    uint8_t version;           /* DASH_FOCUS_VERSION, for the NVS blob */
    uint8_t manual;            /* dash_focus_t chosen by hand */
    uint16_t from_min, to_min; /* automatic sleep, local minutes 0..1439; equal = none */
    int64_t manual_until;      /* manual sleep ends here (UTC s); 0 = when turned off */
    int64_t skip_until;        /* automatic sleep switched off by hand until here (UTC s) */
} dash_focus_state_t;

void dash_focus_init(dash_focus_state_t *f);
bool dash_focus_valid(const dash_focus_state_t *f); /* a blob read back from storage */
bool dash_focus_has_window(const dash_focus_state_t *f);
bool dash_focus_in_window(const dash_focus_state_t *f, int64_t utc);
/* The first moment after utc whose local time is minute `min` of the day (UTC s). */
int64_t dash_focus_next_local(int64_t utc, int min);
/* The mode in force. Without a valid clock only the manual choice counts. */
dash_focus_t dash_focus_effective(const dash_focus_state_t *f, int64_t utc, bool clock_valid);
/* A choice made by hand. Sleep lasts until the window's next end (06:00) or until turned off;
 * quiet or off inside the window keeps the automatic sleep away until the window ends.
 * Returns true when the stored state changed. */
bool dash_focus_choose(dash_focus_state_t *f, dash_focus_t mode, int64_t utc, bool clock_valid);
/* Forget what has run out (manual sleep, a skipped window). Returns true when it changed. */
bool dash_focus_expire(dash_focus_state_t *f, int64_t utc);
/* A new automatic window; from == to switches it off. False for values out of range. */
bool dash_focus_set_window(dash_focus_state_t *f, int from_min, int to_min);
/* AI agent pushes that need the user (needs you, failed) get through quiet and sleep. */
bool dash_focus_breaks_through(int src, int kind);
