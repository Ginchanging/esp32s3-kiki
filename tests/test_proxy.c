#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "dash_model.h"

static void check_parse(dash_proxy_t *p, const char *path)
{
    FILE *file = fopen(path, "rb");
    assert(file);
    char json[8192];
    size_t n = fread(json, 1, sizeof(json), file);
    assert(n && n < sizeof(json) && feof(file));
    fclose(file);
    assert(dash_proxy_parse(p, json, n));
    assert(p->have && p->configured && p->health == DASH_PROXY_HEALTH_FAIL);
    assert(p->probe_at > 0 && p->tcp_ok && !p->tls_ok && p->tcp_ms == 148 && p->rtt_hist_len == 60);
    assert(p->aws_online && p->aws_ever_reported && p->xray_ok && p->listen_443 && !p->ip_match);
    assert(p->conns == 4 && p->peers == 2 && p->month_mb == 18841);
    assert(!strcmp(p->exit_ip, "198.51.100.7") && !strcmp(p->expected_ip, "203.0.113.10"));
    assert(p->target_count == 6 && p->targets[4].is_stream);
    assert(p->transit_count == 5 && p->transits[0].ok_pct == 100);
    assert(p->event_count == 1 && p->events[0].kind == DASH_PEVK_IP_DRIFT && p->events[0].level == 2);
    cJSON *root = cJSON_ParseWithLength(json, n);
    assert(root);
    char *raw = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(root, "proxy"));
    assert(raw);
    dash_proxy_t next;
    dash_proxy_init(&next);
    assert(dash_proxy_parse(&next, raw, strlen(raw)+1));
    assert(memcmp(p, &next, sizeof(next)) == 0);
    cJSON_free(raw);
    cJSON_Delete(root);

    static const char *const bad[] = {
        "{", "{\"configured\":false}", "{\"schema\":1,\"configured\":1}",
        "{\"schema\":2,\"configured\":false}", "{\"schema\":1,\"configured\":true}",
        "{\"schema\":1,\"configured\":false} {}", "{\"proxy\":null}",
        "{\"schema\":1,\"configured\":true,\"generated_at\":1e500,\"health\":\"ok\",\"hub_probe\":{},\"aws\":{}}",
    };
    p->fetch_failures = 2;
    next = *p;
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) {
        assert(!dash_proxy_parse(p, bad[i], strlen(bad[i])));
        assert(memcmp(p, &next, sizeof(next)) == 0);
    }
    assert(dash_proxy_parse(p, json, n) && p->fetch_failures == 0);
}

static void check_status(dash_proxy_t *p, int64_t now)
{
    dash_proxy_t snapshot = *p;
    dash_proxy_init(p);
    assert(dash_proxy_status(p, now) == DASH_PROXY_WAIT);
    p->fetch_failures = 1;
    assert(dash_proxy_status(p, now) == DASH_PROXY_ERROR);
    assert(dash_proxy_health(p, now) == DASH_PROXY_HEALTH_NONE);
    const char disabled[] = "{\"schema\":1,\"configured\":false}";
    assert(dash_proxy_parse(p, disabled, sizeof(disabled)-1));
    assert(dash_proxy_status(p, now) == DASH_PROXY_DISABLED);
    *p = snapshot;
    assert(dash_proxy_status(p, now) == DASH_PROXY_LIVE);
    assert(dash_proxy_health(p, now) == DASH_PROXY_HEALTH_FAIL);
    assert(dash_proxy_status(p, p->generated_at+90) == DASH_PROXY_LIVE);
    assert(dash_proxy_status(p, p->generated_at+91) == DASH_PROXY_STALE);
    assert(dash_proxy_status(p, p->generated_at-6) == DASH_PROXY_STALE);
    assert(dash_proxy_health(p, p->generated_at+91) == DASH_PROXY_HEALTH_NONE);
    p->fetch_failures = 1;
    assert(dash_proxy_status(p, now) == DASH_PROXY_ERROR);
    p->fetch_failures = 0;
    p->probe_at = 0;
    p->aws_ever_reported = false;
    assert(dash_proxy_status(p, now) == DASH_PROXY_WAIT);
    *p = snapshot;
}

static void check_events(dash_proxy_t *p, int64_t now)
{
    dash_proxy_cursor_t cursor = {0};
    dash_proxy_event_t out[DASH_PROXY_MAX_EVENTS];
    assert(dash_proxy_take_new(&cursor, p, p->generated_at+91, out, 6) == 0);
    assert(!cursor.baseline);
    assert(dash_proxy_take_new(&cursor, p, now, out, 6) == 0);
    int64_t first = p->events[0].id;
    assert(cursor.baseline && cursor.last_id == first);
    p->event_count = 6;
    p->events[1] = (dash_proxy_event_t){.id = first+3, .at = now, .kind = DASH_PEVK_LINK_UP};
    p->events[2] = (dash_proxy_event_t){.id = first+2, .at = now-300, .kind = DASH_PEVK_LINK_DOWN, .level = 2};
    p->events[3] = (dash_proxy_event_t){.id = first+1, .at = now-301};
    p->events[4] = (dash_proxy_event_t){.id = first+9, .at = now+6};
    p->events[5] = (dash_proxy_event_t){.id = first+4, .at = now+5};
    assert(dash_proxy_take_new(&cursor, p, now, out, 1) == 1);
    assert(out[0].id == first+2);
    assert(dash_proxy_take_new(&cursor, p, now, out, 6) == 2);
    assert(out[0].id == first+3 && out[1].id == first+4);
    assert(dash_proxy_take_new(&cursor, p, now, out, 6) == 0);
    assert(dash_proxy_take_new(&cursor, p, now+1, out, 6) == 0);
}

static void check_led(const dash_proxy_t *p, int64_t now)
{
    dash_state_t st;
    dash_state_init(&st);
    st.net = DASH_NET_ONLINE;
    st.have_hub = true;
    st.last_fetch_ok = now;
    st.generated_at = now;
    st.proxy = *p;
    dash_led_timers_t timers = {0};
    assert(dash_led_pattern(&st, &timers, now, 1000) == DASH_LED_RED);
    st.proxy.health = DASH_PROXY_HEALTH_WARN;
    assert(dash_led_pattern(&st, &timers, now, 1000) == DASH_LED_YELLOW);
    st.have_hub = false;
    assert(dash_led_pattern(&st, &timers, now, 1000) == DASH_LED_YELLOW);
    st.have_hub = true;
    st.fetch_failures = DASH_OFFLINE_AFTER_FAILS;
    assert(dash_led_pattern(&st, &timers, now, 1000) == DASH_LED_OFFLINE);
    st.sign_mode = DASH_SIGN_DND;
    assert(dash_led_pattern(&st, &timers, now, 1000) == DASH_LED_SIGN_DND);
    st.focus = DASH_FOCUS_SLEEP;
    timers.agent_until_ms = 2000;
    timers.agent_src = DASH_SRC_PROXY;
    timers.agent_kind = DASH_MSG_ERROR;
    assert(dash_led_pattern(&st, &timers, now, 1000) == DASH_LED_OFF);
    st.focus = DASH_FOCUS_OFF;
    assert(dash_led_pattern(&st, &timers, now, 1000) == DASH_LED_AGENT_ERROR);
    st.night = true;
    assert(dash_led_pattern(&st, &timers, now, 1000) == DASH_LED_OFF);
    st.night = false;
    st.fetch_failures = 0;
    st.sign_mode = DASH_SIGN_OFF;
    assert(dash_led_pattern(&st, &timers, now+100, 2000) == DASH_LED_OFF);
    st.proxy.fetch_failures = 1;
    assert(dash_led_pattern(&st, &timers, now, 2000) == DASH_LED_OFF);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    dash_proxy_t p;
    dash_proxy_init(&p);
    check_parse(&p, argv[1]);
    int64_t now = p.generated_at+3;
    check_status(&p, now);
    check_events(&p, now);
    check_led(&p, now);
    puts("proxy model, events, freshness and LED priorities passed");
    return 0;
}
