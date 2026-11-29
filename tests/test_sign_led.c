/* The status sign owns the LED below night and short notification flashes. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "dash_model.h"

int main(void)
{
    static dash_state_t st;
    dash_led_timers_t t = {0};
    const int64_t now = 1764300000, ms = 1000000;
    st.have_hub = true;
    st.generated_at = now;
    st.last_fetch_ok = now;
    st.net = DASH_NET_ONLINE;
    st.run_count = 1;
    st.runs[0].state = DASH_RUN_FAILURE;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_RED);

    st.sign_mode = DASH_SIGN_ONAIR;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_SIGN_ONAIR); /* not CI red */
    st.sign_mode = DASH_SIGN_DND;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_SIGN_DND);
    st.sign_mode = DASH_SIGN_BRB;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_SIGN_BRB);
    st.sign_mode = DASH_SIGN_SLEEP;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_SIGN_SLEEP);
    st.sign_mode = DASH_SIGN_CUSTOM;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_SIGN_CUSTOM);
    st.pomo_phase = DASH_POMO_FOCUS;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_SIGN_CUSTOM);

    /* A new notification still flashes for its few seconds. */
    t.agent_until_ms = ms + 3000;
    t.agent_kind = DASH_MSG_ATTENTION;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_AGENT_ATTN);
    t.agent_until_ms = 0;
    t.muse_until_ms = ms + 3000;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_MUSE_FLASH);
    t.muse_until_ms = 0;
    /* Night always wins. */
    st.night = true;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_OFF);
    st.night = false;
    /* Out-of-range values are ignored. */
    st.sign_mode = DASH_SIGN_COUNT;
    assert(dash_led_pattern(&st, &t, now, ms) == DASH_LED_POMO_FOCUS || dash_led_pattern(&st, &t, now, ms) == DASH_LED_RED);

    /* Colours: ON AIR is steady; the others breathe but never go dark. */
    uint8_t r, g, b, r2, g2, b2;
    dash_led_color(DASH_LED_SIGN_ONAIR, &t, 0, &r, &g, &b);
    dash_led_color(DASH_LED_SIGN_ONAIR, &t, 1234, &r2, &g2, &b2);
    assert(r && b && r == r2 && b == b2);
    for (int p = DASH_LED_SIGN_DND; p <= DASH_LED_SIGN_CUSTOM; ++p) {
        if (p == DASH_LED_SIGN_ONAIR) continue;
        int lo = 999, hi = 0;
        for (int64_t at = 0; at < 4000; at += 100) {
            dash_led_color((dash_led_pattern_t)p, &t, at, &r, &g, &b);
            int sum = r + g + b;
            lo = sum < lo ? sum : lo;
            hi = sum > hi ? sum : hi;
        }
        assert(lo > 0 && hi > lo * 2);
    }
    puts("sign led ok");
    return 0;
}
