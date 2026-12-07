#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "dash_clock.h"

static void spell(bool zh, int h, int m, char *out, size_t cap, int *dots_out)
{
    int rows = 0, cols = 0;
    dash_clock_word_dims(zh, &rows, &cols);
    bool lit[DASH_CLOCK_WORD_MAX_CELLS];
    int dots = dash_clock_word_lit(zh, h, m, lit, rows * cols);
    if (dots_out) *dots_out = dots;
    size_t pos = 0;
    out[0] = '\0';
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            if (!lit[r * cols + c]) continue;
            const char *ch = dash_clock_word_cell(zh, r, c);
            size_t len = strlen(ch);
            assert(pos + len < cap);
            memcpy(out + pos, ch, len);
            pos += len;
            out[pos] = '\0';
        }
    }
}

int main(void)
{
    /* Local time conversion (+08:00) and midnight wrap */
    dash_clock_tm_t tm;
    dash_clock_local(1796042006, false, &tm);
    assert(!tm.valid);

    /* 2026-11-30 12:33:26 UTC -> 2026-11-30 20:33:26 UTC+8 (Monday) */
    dash_clock_local(1796042006, true, &tm);
    assert(tm.valid);
    assert(tm.year == 2026 && tm.mon == 11 && tm.mday == 30);
    assert(tm.h == 20 && tm.m == 33 && tm.s == 26 && tm.wday == 1);

    /* Cross-day: 2026-11-30 16:05:09 UTC -> 2026-12-01 00:05:09 UTC+8 (Tuesday) */
    dash_clock_local(1796054709, true, &tm);
    assert(tm.valid);
    assert(tm.year == 2026 && tm.mon == 12 && tm.mday == 1);
    assert(tm.h == 0 && tm.m == 5 && tm.s == 9 && tm.wday == 2);

    /* Style clamping and cyclic stepping */
    assert(dash_clock_style_clamp(-1) == DASH_CLOCK_PIXEL);
    assert(dash_clock_style_clamp(99) == DASH_CLOCK_PIXEL);
    assert(dash_clock_style_clamp(DASH_CLOCK_WORD) == DASH_CLOCK_WORD);
    assert(dash_clock_style_step(0, -1) == DASH_CLOCK_STYLES - 1);
    assert(dash_clock_style_step(DASH_CLOCK_STYLES - 1, 1) == 0);
    assert(dash_clock_style_step(2, DASH_CLOCK_STYLES * 3 + 2) == 4);
    assert(dash_clock_style_step(2, -DASH_CLOCK_STYLES * 2 - 3) == DASH_CLOCK_STYLES - 1);

    /* 7-segment masks */
    assert(dash_clock_seg7(0) == 0x3F);
    assert(dash_clock_seg7(1) == 0x06);
    assert(dash_clock_seg7(8) == 0x7F);
    assert(dash_clock_seg7(9) == 0x6F);
    assert(dash_clock_seg7('-') == 0x40);
    assert(dash_clock_seg7(-1) == 0x40);
    assert(dash_clock_seg7(10) == 0x00);

    /* Chinese word clock: spot checks + every minute valid */
    char buf[128];
    int dots = -1;
    const struct { int h, m; const char *expect; } zh_cases[] = {
        {0, 0, "现在是凌晨零点整"},
        {0, 5, "现在是凌晨零点零五分"},
        {1, 10, "现在是凌晨一点十分"},
        {2, 15, "现在是凌晨两点十五分"},
        {5, 20, "现在是早上五点二十分"},
        {7, 59, "现在是早上七点五十九分"},
        {8, 5, "现在是上午八点零五分"},
        {10, 0, "现在是上午十点整"},
        {11, 11, "现在是上午十一点十一分"},
        {12, 0, "现在是中午十二点整"},
        {12, 5, "现在是中午十二点零五分"},
        {12, 30, "现在是中午十二点三十分"},
        {13, 45, "现在是中午一点四十五分"},
        {14, 0, "现在是下午两点整"},
        {17, 29, "现在是傍晚五点二十九分"},
        {18, 49, "现在是傍晚六点四十九分"},
        {19, 1, "现在是晚上七点零一分"},
        {20, 33, "现在是晚上八点三十三分"},
        {23, 59, "现在是晚上十一点五十九分"},
    };
    for (size_t i = 0; i < sizeof(zh_cases) / sizeof(zh_cases[0]); ++i) {
        spell(true, zh_cases[i].h, zh_cases[i].m, buf, sizeof(buf), &dots);
        assert(dots == 0);
        if (strcmp(buf, zh_cases[i].expect) != 0) {
            fprintf(stderr, "zh %02d:%02d got '%s', expected '%s'\n",
                    zh_cases[i].h, zh_cases[i].m, buf, zh_cases[i].expect);
            return 1;
        }
    }
    /* Exhaustive sanity check: all 1440 Chinese minutes produce non-empty reading */
    for (int h = 0; h < 24; ++h) {
        for (int m = 0; m < 60; ++m) {
            spell(true, h, m, buf, sizeof(buf), &dots);
            assert(dots == 0);
            assert(strncmp(buf, "现在是", strlen("现在是")) == 0);
            assert(strstr(buf, "点") != NULL);
            if (m == 0) assert(strstr(buf, "整") != NULL);
            else assert(strstr(buf, "分") != NULL);
        }
    }

    /* English QlockTwo word clock */
    const struct { int h, m; const char *expect; int dots; } en_cases[] = {
        {0, 0, "ITISTWELVEOCLOCK", 0},
        {8, 0, "ITISEIGHTOCLOCK", 0},
        {8, 3, "ITISEIGHTOCLOCK", 3},
        {8, 5, "ITISFIVEPASTEIGHT", 0},
        {8, 15, "ITISAQUARTERPASTEIGHT", 0},
        {8, 30, "ITISHALFPASTEIGHT", 0},
        {8, 35, "ITISTWENTYFIVETONINE", 0},
        {8, 39, "ITISTWENTYFIVETONINE", 4},
        {12, 45, "ITISAQUARTERTOONE", 0},
        {20, 33, "ITISHALFPASTEIGHT", 3},
        {23, 55, "ITISFIVETOTWELVE", 0},
        {23, 59, "ITISFIVETOTWELVE", 4},
        {9, 10, "ITISTENPASTNINE", 0},
        {10, 0, "ITISTENOCLOCK", 0},
    };
    for (size_t i = 0; i < sizeof(en_cases) / sizeof(en_cases[0]); ++i) {
        spell(false, en_cases[i].h, en_cases[i].m, buf, sizeof(buf), &dots);
        if (strcmp(buf, en_cases[i].expect) != 0 || dots != en_cases[i].dots) {
            fprintf(stderr, "en %02d:%02d got '%s' (+%d), expected '%s' (+%d)\n",
                    en_cases[i].h, en_cases[i].m, buf, dots, en_cases[i].expect, en_cases[i].dots);
            return 1;
        }
    }

    /* Offline HKO lunar dates (2026..2099) */
    dash_lunar_t lu;
    assert(dash_clock_lunar(2026, 1, 1, &lu) && lu.valid && lu.month == 11 && lu.day == 13 && !lu.leap);
    dash_clock_lunar_zh(&lu, buf, sizeof(buf));
    assert(strcmp(buf, "冬月十三") == 0);

    assert(dash_clock_lunar(2026, 1, 19, &lu) && lu.month == 12 && lu.day == 1 && !lu.leap);
    dash_clock_lunar_zh(&lu, buf, sizeof(buf));
    assert(strcmp(buf, "腊月初一") == 0);

    assert(dash_clock_lunar(2026, 2, 17, &lu) && lu.month == 1 && lu.day == 1 && !lu.leap);
    dash_clock_lunar_zh(&lu, buf, sizeof(buf));
    assert(strcmp(buf, "正月初一") == 0);

    /* Matches reference photo IMG_2704.HEIC: 2026-11-30 -> 十月廿二, Nov 9 & Dec 9 -> lunar 1st */
    assert(dash_clock_lunar(2026, 11, 30, &lu) && lu.month == 10 && lu.day == 22 && !lu.leap);
    dash_clock_lunar_zh(&lu, buf, sizeof(buf));
    assert(strcmp(buf, "十月廿二") == 0);

    assert(dash_clock_lunar(2026, 11, 9, &lu) && lu.month == 10 && lu.day == 1 && !lu.leap);
    assert(dash_clock_lunar(2026, 12, 9, &lu) && lu.month == 11 && lu.day == 1 && !lu.leap);

    /* Leap month check: 2028 has leap 5th lunar month (starts 2028-06-23) */
    assert(dash_clock_lunar(2028, 6, 23, &lu) && lu.month == 5 && lu.day == 1 && lu.leap);
    dash_clock_lunar_zh(&lu, buf, sizeof(buf));
    assert(strcmp(buf, "闰五月初一") == 0);

    /* Out-of-range year fails gracefully */
    assert(!dash_clock_lunar(2025, 12, 31, &lu) && !lu.valid);
    assert(!dash_clock_lunar(2100, 1, 1, &lu) && !lu.valid);

    /* 6x7 Month grid for 2026-11 (Nov 1 is Sunday) */
    dash_cal_cell_t grid[42];
    dash_clock_month_grid(2026, 11, 30, grid);
    assert(grid[0].in_month && grid[0].mday == 1);
    assert(grid[8].in_month && grid[8].mday == 9 && grid[8].lunar_first);
    assert(grid[29].in_month && grid[29].mday == 30 && grid[29].is_today);
    assert(!grid[30].in_month && grid[30].mon == 12 && grid[30].mday == 1);
    assert(!grid[38].in_month && grid[38].mon == 12 && grid[38].mday == 9 && grid[38].lunar_first);
    assert(!grid[41].in_month && grid[41].mon == 12 && grid[41].mday == 12);
    return 0;
}
