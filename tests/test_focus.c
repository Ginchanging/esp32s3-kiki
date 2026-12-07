/* Control center focus: quiet / sleep, the daily automatic sleep window, and what gets through. */
#include <assert.h>
#include <stdio.h>

#include "dash_model.h"

/* 2026-11-29 00:00 local (UTC+8) */
static const int64_t MIDNIGHT = 1795881600;

static int64_t at(int day, int hh, int mm)
{
    return MIDNIGHT + (int64_t)day * 86400 + hh * 3600 + mm * 60;
}

int main(void)
{
    dash_focus_state_t f;
    dash_focus_init(&f);
    assert(dash_focus_valid(&f) && dash_focus_has_window(&f));

    /* 02:00-06:00 every night, sleep only inside it. */
    assert(dash_focus_effective(&f, at(0, 1, 59), true) == DASH_FOCUS_OFF);
    assert(dash_focus_effective(&f, at(0, 2, 0), true) == DASH_FOCUS_SLEEP);
    assert(dash_focus_effective(&f, at(0, 5, 59), true) == DASH_FOCUS_SLEEP);
    assert(dash_focus_effective(&f, at(0, 6, 0), true) == DASH_FOCUS_OFF);
    assert(dash_focus_effective(&f, at(0, 3, 0), false) == DASH_FOCUS_OFF); /* no clock, no schedule */
    assert(dash_focus_next_local(at(0, 6, 0), 360) == at(1, 6, 0));
    assert(dash_focus_next_local(at(0, 5, 0), 360) == at(0, 6, 0));

    /* A window across midnight. */
    dash_focus_state_t late = f;
    assert(dash_focus_set_window(&late, 23 * 60 + 30, 7 * 60));
    assert(dash_focus_effective(&late, at(0, 23, 45), true) == DASH_FOCUS_SLEEP);
    assert(dash_focus_effective(&late, at(1, 6, 59), true) == DASH_FOCUS_SLEEP);
    assert(dash_focus_effective(&late, at(1, 7, 0), true) == DASH_FOCUS_OFF);
    assert(!dash_focus_set_window(&late, 1440, 0));
    assert(dash_focus_set_window(&late, 0, 0) && !dash_focus_has_window(&late));
    assert(dash_focus_effective(&late, at(0, 3, 0), true) == DASH_FOCUS_OFF);

    /* Switched off inside the window: awake until it ends, asleep again the next night. */
    dash_focus_state_t g = f;
    assert(dash_focus_choose(&g, DASH_FOCUS_OFF, at(0, 3, 0), true));
    assert(dash_focus_effective(&g, at(0, 3, 1), true) == DASH_FOCUS_OFF);
    assert(dash_focus_effective(&g, at(0, 5, 59), true) == DASH_FOCUS_OFF);
    assert(dash_focus_expire(&g, at(0, 6, 0)) && !g.skip_until);
    assert(dash_focus_effective(&g, at(1, 2, 30), true) == DASH_FOCUS_SLEEP);
    /* Quiet inside the window works the same way. */
    g = f;
    dash_focus_choose(&g, DASH_FOCUS_QUIET, at(0, 4, 0), true);
    assert(dash_focus_effective(&g, at(0, 4, 1), true) == DASH_FOCUS_QUIET);
    assert(dash_focus_effective(&g, at(0, 12, 0), true) == DASH_FOCUS_QUIET);
    assert(dash_focus_effective(&g, at(1, 3, 0), true) == DASH_FOCUS_SLEEP); /* sleep outranks quiet */
    assert(dash_focus_effective(&g, at(1, 7, 0), true) == DASH_FOCUS_QUIET); /* and quiet is back */

    /* Manual sleep lasts until the next 06:00 (or until switched off). */
    g = f;
    assert(dash_focus_choose(&g, DASH_FOCUS_SLEEP, at(0, 14, 0), true));
    assert(g.manual_until == at(1, 6, 0));
    assert(dash_focus_effective(&g, at(0, 23, 0), true) == DASH_FOCUS_SLEEP);
    assert(dash_focus_effective(&g, at(1, 6, 0), true) == DASH_FOCUS_OFF);
    assert(dash_focus_expire(&g, at(1, 6, 0)) && g.manual == DASH_FOCUS_OFF);
    assert(!dash_focus_expire(&g, at(1, 6, 1)));
    g = f;
    dash_focus_choose(&g, DASH_FOCUS_SLEEP, at(0, 1, 0), true);
    assert(g.manual_until == at(0, 6, 0)); /* before bed: this morning */
    assert(dash_focus_choose(&g, DASH_FOCUS_OFF, at(0, 1, 30), true));
    assert(dash_focus_effective(&g, at(0, 1, 31), true) == DASH_FOCUS_OFF);
    assert(dash_focus_effective(&g, at(0, 2, 0), true) == DASH_FOCUS_SLEEP); /* the schedule still runs */
    /* Without a window or a clock, manual sleep lasts until switched off. */
    g = late;
    dash_focus_choose(&g, DASH_FOCUS_SLEEP, at(0, 14, 0), true);
    assert(!g.manual_until && dash_focus_effective(&g, at(5, 14, 0), true) == DASH_FOCUS_SLEEP);
    g = f;
    dash_focus_choose(&g, DASH_FOCUS_SLEEP, 0, false);
    assert(!g.manual_until && dash_focus_effective(&g, 0, false) == DASH_FOCUS_SLEEP);
    /* Choosing the same thing again changes nothing. */
    g = f;
    assert(!dash_focus_choose(&g, DASH_FOCUS_OFF, at(0, 12, 0), true));
    assert(dash_focus_choose(&g, DASH_FOCUS_QUIET, at(0, 12, 0), true));
    assert(!dash_focus_choose(&g, DASH_FOCUS_QUIET, at(0, 12, 5), true));

    /* Stored blobs are checked. */
    g = f;
    g.manual = DASH_FOCUS_COUNT;
    assert(!dash_focus_valid(&g));
    g = f;
    g.version = 0;
    assert(!dash_focus_valid(&g));

    /* Only an AI agent that needs you or failed gets through. */
    assert(dash_focus_breaks_through(DASH_SRC_CLAUDE, DASH_MSG_ATTENTION));
    assert(dash_focus_breaks_through(DASH_SRC_CODEX, DASH_MSG_ERROR));
    assert(!dash_focus_breaks_through(DASH_SRC_CLAUDE, DASH_MSG_DONE));
    assert(!dash_focus_breaks_through(DASH_SRC_EXT, DASH_MSG_ATTENTION)); /* hotspot alert */
    assert(!dash_focus_breaks_through(DASH_SRC_MUSE, DASH_MSG_INFO));
    assert(!dash_focus_breaks_through(DASH_SRC_IPHONE, DASH_MSG_ERROR));

    /* The LED: quiet holds back flashes, sleep keeps it dark, night still wins. */
    static dash_state_t st;
    dash_led_timers_t t = {0};
    const int64_t now = 1764300000, ms = 1000000;
    st.have_hub = true;
    st.generated_at = now;
    st.last_fetch_ok = now;
    st.net = DASH_NET_ONLINE;
    st.pomo_phase = DASH_POMO_FOCUS;
    t.muse_until_ms = ms + 3000;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_MUSE_FLASH);
    st.focus = DASH_FOCUS_QUIET;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_POMO_FOCUS);
    t.muse_until_ms = 0;
    t.agent_until_ms = ms + 3000;
    t.agent_kind = DASH_MSG_DONE;
    t.agent_src = DASH_SRC_CLAUDE;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_POMO_FOCUS);
    t.agent_kind = DASH_MSG_ATTENTION;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_AGENT_ATTN);
    t.agent_src = DASH_SRC_EXT;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_POMO_FOCUS);
    t.agent_until_ms = 0;
    t.success_until_ms = ms + 3000;
    st.pomo_phase = DASH_POMO_IDLE;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_OFF); /* no green flash either */
    st.sign_mode = DASH_SIGN_ONAIR;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_SIGN_ONAIR); /* quiet keeps the sign */
    st.focus = DASH_FOCUS_SLEEP;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_OFF);
    t.agent_until_ms = ms + 3000;
    t.agent_src = DASH_SRC_CODEX;
    t.agent_kind = DASH_MSG_ERROR;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_AGENT_ERROR);
    st.night = true;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_OFF);

    printf("focus ok\n");
    return 0;
}
