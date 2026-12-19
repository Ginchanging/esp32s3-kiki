/* UTC can be unset at cold boot. LVGL's independent millisecond counter can wrap. */
#include "dash_ui.h"

#include <assert.h>
#include <time.h>

static dash_state_t state;
static uint32_t ticks = 2000;
static uint16_t pixels[DASH_UI_W * DASH_UI_H];
static const int64_t now = 1794844800;
static int saves, count, minutes, day;

static uint32_t clock_ms(void) { return ticks; }
static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *px)
{
    (void)area;
    (void)px;
    lv_display_flush_ready(d);
}

static void save_totals(int n, int m, int yday)
{
    ++saves;
    count = n;
    minutes = m;
    day = yday;
}

static void test_cold_boot(void)
{
    time_t local = now + DASH_TZ_OFFSET_S;
    struct tm date;
    gmtime_r(&local, &date);
    const int today = date.tm_year * 400 + date.tm_yday;
    dash_pomo_day_t week[DASH_DAYS] = {0};
    dash_pomo_week_put(week, dash_local_day(now), 3, 75);
    dash_ui_pomo_restore(3, 75, today);
    dash_ui_pomo_week_restore(week);
    dash_ui_set_pomo_cb(save_totals);
    state.clock_valid = false;
    dash_ui_update(&state, 2);
    state.clock_valid = true;
    dash_ui_update(&state, now);
    dash_ui_pomo_week(week);
    assert(!saves && week[0].count == 3 && week[0].minutes == 75);

    /* A focus completed before sync belongs to the first known day. */
    state.clock_valid = false;
    dash_ui_pomo_duration_restore(15);
    dash_ui_pomo_toggle();
    ticks += 15 * 60000;
    dash_ui_update(&state, 902);
    assert(!saves);
    state.clock_valid = true;
    dash_ui_update(&state, now);
    dash_ui_update(&state, now + 1);
    assert(saves == 1 && count == 4 && minutes == 90 && day == today);
    dash_ui_update(&state, now + 86400);
    assert(saves == 2 && count == 0 && minutes == 0 && day != today);
    dash_ui_pomo_week(week);
    assert(week[0].count == 4 && week[0].minutes == 90);
}

static void test_long_uptime(void)
{
    ticks = 25u * 86400000u;
    dash_ui_focus_choose(DASH_FOCUS_SLEEP);
    assert(dash_ui_screen_off());
    dash_ui_knob(DASH_KNOB_CLICK, 0);
    assert(!dash_ui_screen_off());
    ticks += 30000;
    dash_ui_update(&state, now + 86400);
    assert(dash_ui_screen_off());

    ticks = UINT32_MAX - 15000;
    const dash_muse_msg_t alert = {.src = DASH_SRC_CODEX, .kind = DASH_MSG_ATTENTION};
    dash_ui_show_agent(&alert, 6000);
    assert(!dash_ui_screen_off());
    ticks += 29999;
    dash_ui_update(&state, now + 86400);
    assert(!dash_ui_screen_off());
    ++ticks;
    dash_ui_update(&state, now + 86400);
    assert(dash_ui_screen_off());
}

int main(void)
{
    lv_init();
    lv_tick_set_cb(clock_ms);
    lv_display_t *display = lv_display_create(DASH_UI_W, DASH_UI_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush);
    dash_state_init(&state);
    dash_ui_create(display, DASH_LANG_EN);
    test_cold_boot();
    test_long_uptime();
    return 0;
}
