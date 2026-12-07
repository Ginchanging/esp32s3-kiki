#include "dash_clock.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "dash_model.h"

void dash_clock_local(int64_t utc, bool clock_valid, dash_clock_tm_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!clock_valid) return;
    time_t t = (time_t)(utc + DASH_TZ_OFFSET_S);
    struct tm tm;
    gmtime_r(&t, &tm);
    out->h = tm.tm_hour;
    out->m = tm.tm_min;
    out->s = tm.tm_sec;
    out->wday = tm.tm_wday;
    out->mon = tm.tm_mon + 1;
    out->mday = tm.tm_mday;
    out->year = tm.tm_year + 1900;
    out->valid = true;
}

int dash_clock_style_clamp(int style)
{
    if (style < 0 || style >= DASH_CLOCK_STYLES) return DASH_CLOCK_PIXEL;
    return style;
}

int dash_clock_style_step(int style, int delta)
{
    int base = dash_clock_style_clamp(style);
    int n = DASH_CLOCK_STYLES;
    return ((base + delta % n) % n + n) % n;
}

uint8_t dash_clock_seg7(int digit)
{
    static const uint8_t map[10] = {
        0x3F, /* 0: A B C D E F */
        0x06, /* 1: B C */
        0x5B, /* 2: A B D E G */
        0x4F, /* 3: A B C D G */
        0x66, /* 4: B C F G */
        0x6D, /* 5: A C D F G */
        0x7D, /* 6: A C D E F G */
        0x07, /* 7: A B C */
        0x7F, /* 8: A B C D E F G */
        0x6F, /* 9: A B C D F G */
    };
    if (digit >= 0 && digit <= 9) return map[digit];
    if (digit == '-' || digit == -1) return 0x40; /* G: dash */
    return 0;
}

/* ------------------------------------------------------------------ word clock */

#define ZH_ROWS 8
#define ZH_COLS 8
#define EN_ROWS 10
#define EN_COLS 11

/* 8x8 Chinese character matrix: every minute 00:00..23:59 reads strictly in
 * reading order (left-to-right, top-to-bottom), with no awkward line splits
 * inside compound hour/ten words (十一, 十二, 二十..五十). */
static const char *const zh_grid[ZH_ROWS][ZH_COLS] = {
    {"现", "在", "是", "岁", "华", "凌", "晨", "晓"},
    {"早", "上", "午", "中", "午", "下", "午", "晴"},
    {"傍", "晚", "晚", "上", "零", "一", "两", "三"},
    {"四", "五", "六", "七", "八", "九", "昼", "夜"},
    {"十", "一", "二", "点", "时", "光", "静", "好"},
    {"零", "二", "三", "四", "五", "十", "须", "臾"},
    {"一", "二", "三", "四", "五", "六", "七", "八"},
    {"九", "星", "河", "伴", "君", "眠", "分", "整"},
};

/* Classic QlockTwo 10x11 English matrix (5-minute resolution + 0..4 corner dots). */
static const char en_grid[EN_ROWS][EN_COLS + 1] = {
    "ITLISASAMPM",
    "ACQUARTERDC",
    "TWENTYFIVEX",
    "HALFSTENFTO",
    "PASTERUNINE",
    "ONESIXTHREE",
    "FOURFIVETWO",
    "EIGHTELEVEN",
    "SEVENTWELVE",
    "TENSEOCLOCK",
};

void dash_clock_word_dims(bool zh, int *rows, int *cols)
{
    if (rows) *rows = zh ? ZH_ROWS : EN_ROWS;
    if (cols) *cols = zh ? ZH_COLS : EN_COLS;
}

const char *dash_clock_word_cell(bool zh, int row, int col)
{
    if (zh) {
        if (row < 0 || row >= ZH_ROWS || col < 0 || col >= ZH_COLS) return "";
        return zh_grid[row][col];
    }
    if (row < 0 || row >= EN_ROWS || col < 0 || col >= EN_COLS) return "";
    static char single[26][2];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 26; ++i) {
            single[i][0] = (char)('A' + i);
            single[i][1] = '\0';
        }
        init = true;
    }
    char c = en_grid[row][col];
    if (c >= 'A' && c <= 'Z') return single[c - 'A'];
    return "";
}

static void mark(bool *lit, int cells, int cols, int r, int c0, int len)
{
    for (int i = 0; i < len; ++i) {
        int idx = r * cols + c0 + i;
        if (idx >= 0 && idx < cells) lit[idx] = true;
    }
}

static int word_lit_zh(int h, int m, bool *lit, int cells)
{
    /* "现在是" */
    mark(lit, cells, ZH_COLS, 0, 0, 3);

    /* Period of day */
    if (h < 5)       mark(lit, cells, ZH_COLS, 0, 5, 2); /* 凌晨 00..04 */
    else if (h < 8)  mark(lit, cells, ZH_COLS, 1, 0, 2); /* 早上 05..07 */
    else if (h < 12) mark(lit, cells, ZH_COLS, 1, 1, 2); /* 上午 08..11 */
    else if (h < 14) mark(lit, cells, ZH_COLS, 1, 3, 2); /* 中午 12..13 */
    else if (h < 17) mark(lit, cells, ZH_COLS, 1, 5, 2); /* 下午 14..16 */
    else if (h < 19) mark(lit, cells, ZH_COLS, 2, 0, 2); /* 傍晚 17..18 */
    else             mark(lit, cells, ZH_COLS, 2, 2, 2); /* 晚上 19..23 */

    /* Hour: 0 -> 零点, 1..12 -> 一..十二点, 13..23 -> 一..十一点 */
    int h12 = h == 0 ? 0 : (h <= 12 ? h : h - 12);
    if (h12 <= 3) {
        mark(lit, cells, ZH_COLS, 2, 4 + h12, 1); /* 零 一 两 三 */
    } else if (h12 <= 9) {
        mark(lit, cells, ZH_COLS, 3, h12 - 4, 1); /* 四 五 六 七 八 九 */
    } else if (h12 == 10) {
        mark(lit, cells, ZH_COLS, 4, 0, 1);       /* 十 */
    } else if (h12 == 11) {
        mark(lit, cells, ZH_COLS, 4, 0, 2);       /* 十一 */
    } else {
        mark(lit, cells, ZH_COLS, 4, 0, 1);       /* 十 */
        mark(lit, cells, ZH_COLS, 4, 2, 1);       /* 二 */
    }
    mark(lit, cells, ZH_COLS, 4, 3, 1);           /* 点 */

    /* Minutes: 00 -> 整; 01..09 -> 零X分; 10..59 -> [二..五]十[一..九]分 */
    if (m == 0) {
        mark(lit, cells, ZH_COLS, 7, 7, 1);       /* 整 */
        return 0;
    }
    int tens = m / 10;
    int ones = m % 10;
    if (tens == 0) {
        mark(lit, cells, ZH_COLS, 5, 0, 1);       /* 零 */
    } else {
        if (tens >= 2) mark(lit, cells, ZH_COLS, 5, tens - 1, 1); /* 二 三 四 五 */
        mark(lit, cells, ZH_COLS, 5, 5, 1);       /* 十 */
    }
    if (ones >= 1 && ones <= 8) {
        mark(lit, cells, ZH_COLS, 6, ones - 1, 1);/* 一..八 */
    } else if (ones == 9) {
        mark(lit, cells, ZH_COLS, 7, 0, 1);       /* 九 */
    }
    mark(lit, cells, ZH_COLS, 7, 6, 1);           /* 分 */
    return 0;
}

static int word_lit_en(int h, int m, bool *lit, int cells)
{
    int m5 = m / 5;
    int dots = m % 5;

    /* IT IS */
    mark(lit, cells, EN_COLS, 0, 0, 2);
    mark(lit, cells, EN_COLS, 0, 3, 2);

    /* Minute phrase */
    switch (m5) {
    case 0:
        mark(lit, cells, EN_COLS, 9, 5, 6); /* OCLOCK */
        break;
    case 1: /* FIVE PAST */
        mark(lit, cells, EN_COLS, 2, 6, 4);
        mark(lit, cells, EN_COLS, 4, 0, 4);
        break;
    case 2: /* TEN PAST */
        mark(lit, cells, EN_COLS, 3, 5, 3);
        mark(lit, cells, EN_COLS, 4, 0, 4);
        break;
    case 3: /* A QUARTER PAST */
        mark(lit, cells, EN_COLS, 1, 0, 1);
        mark(lit, cells, EN_COLS, 1, 2, 7);
        mark(lit, cells, EN_COLS, 4, 0, 4);
        break;
    case 4: /* TWENTY PAST */
        mark(lit, cells, EN_COLS, 2, 0, 6);
        mark(lit, cells, EN_COLS, 4, 0, 4);
        break;
    case 5: /* TWENTY FIVE PAST */
        mark(lit, cells, EN_COLS, 2, 0, 10);
        mark(lit, cells, EN_COLS, 4, 0, 4);
        break;
    case 6: /* HALF PAST */
        mark(lit, cells, EN_COLS, 3, 0, 4);
        mark(lit, cells, EN_COLS, 4, 0, 4);
        break;
    case 7: /* TWENTY FIVE TO */
        mark(lit, cells, EN_COLS, 2, 0, 10);
        mark(lit, cells, EN_COLS, 3, 9, 2);
        break;
    case 8: /* TWENTY TO */
        mark(lit, cells, EN_COLS, 2, 0, 6);
        mark(lit, cells, EN_COLS, 3, 9, 2);
        break;
    case 9: /* A QUARTER TO */
        mark(lit, cells, EN_COLS, 1, 0, 1);
        mark(lit, cells, EN_COLS, 1, 2, 7);
        mark(lit, cells, EN_COLS, 3, 9, 2);
        break;
    case 10: /* TEN TO */
        mark(lit, cells, EN_COLS, 3, 5, 3);
        mark(lit, cells, EN_COLS, 3, 9, 2);
        break;
    case 11: /* FIVE TO */
        mark(lit, cells, EN_COLS, 2, 6, 4);
        mark(lit, cells, EN_COLS, 3, 9, 2);
        break;
    default:
        break;
    }

    int disp_h = (h + (m5 >= 7 ? 1 : 0)) % 12;
    if (disp_h == 0) disp_h = 12;
    switch (disp_h) {
    case 1:  mark(lit, cells, EN_COLS, 5, 0, 3); break; /* ONE */
    case 2:  mark(lit, cells, EN_COLS, 6, 8, 3); break; /* TWO */
    case 3:  mark(lit, cells, EN_COLS, 5, 6, 5); break; /* THREE */
    case 4:  mark(lit, cells, EN_COLS, 6, 0, 4); break; /* FOUR */
    case 5:  mark(lit, cells, EN_COLS, 6, 4, 4); break; /* FIVE */
    case 6:  mark(lit, cells, EN_COLS, 5, 3, 3); break; /* SIX */
    case 7:  mark(lit, cells, EN_COLS, 8, 0, 5); break; /* SEVEN */
    case 8:  mark(lit, cells, EN_COLS, 7, 0, 5); break; /* EIGHT */
    case 9:  mark(lit, cells, EN_COLS, 4, 7, 4); break; /* NINE */
    case 10: mark(lit, cells, EN_COLS, 9, 0, 3); break; /* TEN */
    case 11: mark(lit, cells, EN_COLS, 7, 5, 6); break; /* ELEVEN */
    case 12: mark(lit, cells, EN_COLS, 8, 5, 6); break; /* TWELVE */
    default: break;
    }
    return dots;
}

int dash_clock_word_lit(bool zh, int h, int m, bool *lit, int cells)
{
    if (!lit || cells <= 0) return 0;
    memset(lit, 0, (size_t)cells * sizeof(*lit));
    if (h < 0) h = 0;
    if (h > 23) h = h % 24;
    if (m < 0) m = 0;
    if (m > 59) m = m % 60;
    return zh ? word_lit_zh(h, m, lit, cells) : word_lit_en(h, m, lit, cells);
}

/* ------------------------------------------------------------------ lunar & month grid */

static const uint32_t lunar_table[] = {
#include "dash_lunar_dates.inc"
};

#define LUNAR_FIRST_YEAR 2026
#define LUNAR_LAST_YEAR  (LUNAR_FIRST_YEAR + (int)(sizeof(lunar_table) / sizeof(lunar_table[0])) - 1)

static bool is_leap_year(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static int days_in_month(int y, int m)
{
    static const uint8_t d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 30;
    return m == 2 && is_leap_year(y) ? 29 : (int)d[m - 1];
}

/* Howard Hinnant's civil-to-days algorithm (days since 1970-01-01). */
static int32_t civil_days(int y, int m, int d)
{
    y -= m <= 2;
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    int32_t yoe = (int32_t)(y - era * 400);
    int32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

bool dash_clock_lunar(int year, int mon, int mday, dash_lunar_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (year < LUNAR_FIRST_YEAR || year > LUNAR_LAST_YEAR || mon < 1 || mon > 12 || mday < 1 ||
        mday > days_in_month(year, mon)) {
        return false;
    }
    int32_t dn = civil_days(year, mon, mday);

    /* Before 2026 CNY (2026-02-17): 2025 11th month (30d, from 2025-12-20) and 12th month (29d, from 2026-01-19). */
    int32_t cny2026 = civil_days(2026, 2, 17);
    if (dn < cny2026) {
        int32_t m12_start = civil_days(2026, 1, 19);
        out->year = 2025;
        out->leap = false;
        out->valid = true;
        if (dn < m12_start) {
            out->month = 11;
            out->day = (int)(dn - civil_days(2025, 12, 20)) + 1;
        } else {
            out->month = 12;
            out->day = (int)(dn - m12_start) + 1;
        }
        return true;
    }

    int ly = year;
    int32_t cny = civil_days(ly, 1, 1) + (int32_t)((lunar_table[ly - LUNAR_FIRST_YEAR] >> 17) & 0x7Fu);
    if (dn < cny) {
        --ly;
        cny = civil_days(ly, 1, 1) + (int32_t)((lunar_table[ly - LUNAR_FIRST_YEAR] >> 17) & 0x7Fu);
    }

    uint32_t val = lunar_table[ly - LUNAR_FIRST_YEAR];
    int leap_m = (int)(val & 0x0Fu);
    uint32_t mask = (val >> 4) & 0x1FFFu;
    int off = (int)(dn - cny);
    int lm = 1;
    bool in_leap = false;
    for (int i = 0; i < 13; ++i) {
        int mlen = ((mask >> i) & 1u) ? 30 : 29;
        if (off < mlen) {
            out->year = ly;
            out->month = lm;
            out->day = off + 1;
            out->leap = in_leap;
            out->valid = true;
            return true;
        }
        off -= mlen;
        if (leap_m && !in_leap && lm == leap_m) {
            in_leap = true;
        } else {
            in_leap = false;
            ++lm;
        }
    }
    return false;
}

void dash_clock_lunar_zh(const dash_lunar_t *l, char *buf, size_t cap)
{
    if (!buf || cap == 0) return;
    buf[0] = '\0';
    if (!l || !l->valid || l->month < 1 || l->month > 12 || l->day < 1 || l->day > 30) return;
    static const char *const mon_zh[12] = {
        "正月", "二月", "三月", "四月", "五月", "六月",
        "七月", "八月", "九月", "十月", "冬月", "腊月",
    };
    static const char *const num_zh[10] = {"", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    char day_s[16];
    if (l->day <= 10) {
        snprintf(day_s, sizeof(day_s), "初%s", l->day == 10 ? "十" : num_zh[l->day]);
    } else if (l->day < 20) {
        snprintf(day_s, sizeof(day_s), "十%s", num_zh[l->day - 10]);
    } else if (l->day == 20) {
        snprintf(day_s, sizeof(day_s), "二十");
    } else if (l->day < 30) {
        snprintf(day_s, sizeof(day_s), "廿%s", num_zh[l->day - 20]);
    } else {
        snprintf(day_s, sizeof(day_s), "三十");
    }
    snprintf(buf, cap, "%s%s%s", l->leap ? "闰" : "", mon_zh[l->month - 1], day_s);
}

void dash_clock_month_grid(int year, int mon, int today_mday, dash_cal_cell_t out[42])
{
    if (!out || mon < 1 || mon > 12) return;
    /* 1970-01-01 was Thursday (4); Sunday = 0 .. Saturday = 6. */
    int32_t first_dn = civil_days(year, mon, 1);
    int w0 = (int)((first_dn + 4) % 7);
    if (w0 < 0) w0 += 7;

    int prev_y = mon == 1 ? year - 1 : year;
    int prev_m = mon == 1 ? 12 : mon - 1;
    int prev_days = days_in_month(prev_y, prev_m);
    int cur_days = days_in_month(year, mon);
    int next_y = mon == 12 ? year + 1 : year;
    int next_m = mon == 12 ? 1 : mon + 1;

    for (int i = 0; i < 42; ++i) {
        int d = i - w0 + 1;
        int cy, cm, cd;
        bool in_m;
        if (d <= 0) {
            cy = prev_y;
            cm = prev_m;
            cd = prev_days + d;
            in_m = false;
        } else if (d <= cur_days) {
            cy = year;
            cm = mon;
            cd = d;
            in_m = true;
        } else {
            cy = next_y;
            cm = next_m;
            cd = d - cur_days;
            in_m = false;
        }
        dash_lunar_t l;
        bool has_l = dash_clock_lunar(cy, cm, cd, &l);
        out[i].year = cy;
        out[i].mon = cm;
        out[i].mday = cd;
        out[i].in_month = in_m;
        out[i].is_today = in_m && today_mday > 0 && cd == today_mday;
        out[i].lunar_first = has_l && l.day == 1;
    }
}
