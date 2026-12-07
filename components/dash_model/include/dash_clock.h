/* Pure clock logic: local time breakdown, style cycling, 7-segment masks,
 * bilingual word-clock grids, offline HKO lunar dates (2026..2099), and month calendar grid.
 * No LVGL or ESP-IDF dependencies. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    DASH_CLOCK_PIXEL = 0,
    DASH_CLOCK_FLIP,
    DASH_CLOCK_RECT,      /* minimal full-screen rectangular analog face */
    DASH_CLOCK_BIG,
    DASH_CLOCK_POSTER,    /* bold color-blocked giant day + overlaid month calendar */
    DASH_CLOCK_VFD,
    DASH_CLOCK_WORD,
    DASH_CLOCK_STYLES
} dash_clock_style_t;

typedef struct {
    int h, m, s;        /* 0..23, 0..59, 0..59 */
    int wday;           /* 0 = Sun .. 6 = Sat */
    int mon, mday, year;/* 1..12, 1..31, e.g. 2026 */
    bool valid;
} dash_clock_tm_t;

typedef struct {
    int year;   /* lunar year (e.g. 2026) */
    int month;  /* 1..12 */
    int day;    /* 1..30 */
    bool leap;  /* intercalary month */
    bool valid;
} dash_lunar_t;

typedef struct {
    int year, mon, mday;
    bool in_month;
    bool is_today;
    bool lunar_first; /* 1st day of a lunar month (underlined in Poster calendar) */
} dash_cal_cell_t;

#define DASH_CLOCK_WORD_MAX_CELLS 110 /* English 11x10 = 110, Chinese 8x8 = 64 */

/* Convert UTC epoch seconds to local time (UTC+8). Does not change TZ. */
void dash_clock_local(int64_t utc, bool clock_valid, dash_clock_tm_t *out);

/* Clamp/normalize a persisted or user-supplied style index. */
int dash_clock_style_clamp(int style);

/* Cycle clock style by delta (wrapping around DASH_CLOCK_STYLES). */
int dash_clock_style_step(int style, int delta);

/* 7-segment bitmask: bit 0..6 = A(top), B(tr), C(br), D(bot), E(bl), F(tl), G(mid).
 * Accepts 0..9, or '-' (-1) for a dash; other inputs return 0. */
uint8_t dash_clock_seg7(int digit);

/* Word clock dimensions: zh = 8x8 (64 cells), en = 10x11 (110 cells). */
void dash_clock_word_dims(bool zh, int *rows, int *cols);

/* Static NUL-terminated UTF-8 character at (row, col), or "" if out of range. */
const char *dash_clock_word_cell(bool zh, int row, int col);

/* Mark lit[row * cols + col] = true for the cells that spell out h:m.
 * Clears lit[0..cells-1] first. Returns corner minute dots (0 for zh, m%5 for en). */
int dash_clock_word_lit(bool zh, int h, int m, bool *lit, int cells);

/* Offline Chinese lunar date from Hong Kong Observatory 2026..2099 tables. */
bool dash_clock_lunar(int year, int mon, int mday, dash_lunar_t *out);

/* Format a valid lunar date in Simplified Chinese, e.g. "十月廿二" or "闰六月初一". */
void dash_clock_lunar_zh(const dash_lunar_t *l, char *buf, size_t cap);

/* Build a Sunday-first 6x7 monthly calendar grid for (year, mon), highlighting today_mday
 * (pass 0 for no highlight) and marking lunar 1st-of-month cells. */
void dash_clock_month_grid(int year, int mon, int today_mday, dash_cal_cell_t out[42]);
