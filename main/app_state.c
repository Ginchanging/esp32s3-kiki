#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "campus_net.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "nvs.h"

static SemaphoreHandle_t lock;
static dash_state_t *state;
static dash_led_timers_t led_timers;
static volatile bool dirty = true;
static volatile bool lang_pending;
static volatile dash_lang_t lang_requested;
static volatile bool demo;
static const char *demo_fixture;
static size_t demo_fixture_len;
static volatile bool token_changed, bemfa_changed, led_changed;
static struct {
    int32_t day;
    uint16_t offset;
    uint32_t seq;
    bool pending;
} calendar_query;

static struct {
    dash_action_query_t query;
    app_action_reply_t reply;
    bool pending, replied;
} action_request;

typedef struct {
    int16_t ev, steps;
    uint32_t at_ms;
} knob_msg_t;
static QueueHandle_t knob_q; /* two producers (knob task, serial command), one consumer (UI) */

esp_err_t app_state_init(void)
{
    state = app_malloc_prefer_psram(sizeof(*state));
    if (!state) return ESP_ERR_NO_MEM;
    lock = xSemaphoreCreateMutex();
    if (!lock) {
        heap_caps_free(state);
        state = NULL;
        return ESP_ERR_NO_MEM;
    }
    knob_q = xQueueCreate(16, sizeof(knob_msg_t));
    dash_state_init(state);
    return ESP_OK;
}

void app_knob_push(int ev, int steps)
{
    knob_msg_t m = {.ev = (int16_t)ev, .steps = (int16_t)steps,
                    .at_ms = (uint32_t)(esp_timer_get_time() / 1000)};
    if (knob_q) {
        xQueueSend(knob_q, &m, 0); /* full: drop */
    }
}

bool app_knob_take(int *ev, int *steps, uint32_t *at_ms)
{
    knob_msg_t m;
    if (!knob_q || xQueueReceive(knob_q, &m, 0) != pdTRUE) {
        return false;
    }
    *ev = m.ev;
    *steps = m.steps;
    *at_ms = m.at_ms;
    return true;
}

static int64_t locked_at_us; /* written and read only by the mutex holder */

dash_state_t *app_lock(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    locked_at_us = esp_timer_get_time();
    return state;
}

void app_unlock(bool changed)
{
    if (changed) {
        dirty = true;
    }
    app_perf_lock_held((uint32_t)(esp_timer_get_time() - locked_at_us));
    xSemaphoreGive(lock);
}

void app_request_calendar(int32_t day, uint16_t offset)
{
    app_lock();
    calendar_query.day = day;
    calendar_query.offset = offset;
    ++calendar_query.seq;
    calendar_query.pending = true;
    app_unlock(false);
    app_fetch_wake();
}

bool app_take_calendar_request(int32_t *day, uint16_t *offset, uint32_t *seq)
{
    app_lock();
    bool pending = calendar_query.pending;
    calendar_query.pending = false;
    *day = calendar_query.day;
    *offset = calendar_query.offset;
    *seq = calendar_query.seq;
    app_unlock(false);
    return pending;
}

bool app_calendar_current_locked(uint32_t seq) { return seq == calendar_query.seq; }

uint32_t app_request_action(const dash_action_query_t *query)
{
    app_lock();
    uint32_t seq = ++action_request.reply.seq;
    action_request.query = query ? *query : (dash_action_query_t){0};
    action_request.pending = query != NULL;
    action_request.replied = false;
    app_unlock(false);
    app_fetch_wake();
    return seq;
}

bool app_take_action_request(dash_action_query_t *query, uint32_t *seq)
{
    app_lock();
    bool pending = action_request.pending;
    if (pending) {
        *seq = action_request.reply.seq;
        *query = action_request.query;
        action_request.pending = false;
    }
    app_unlock(false);
    return pending;
}

void app_finish_action_request(uint32_t seq, const char *json, size_t len)
{
    app_lock();
    bool current = seq == action_request.reply.seq;
    if (current) {
        if (demo) {
            json = demo_fixture;
            len = demo_fixture_len;
        }
        action_request.reply.ok = json && dash_actions_parse(&action_request.reply.page,
                                                            &action_request.query, json, len);
        action_request.replied = true;
    }
    app_unlock(current);
}

bool app_take_action_reply(app_action_reply_t *reply)
{
    app_lock();
    bool replied = action_request.replied;
    if (replied) {
        *reply = action_request.reply;
        action_request.replied = false;
    }
    app_unlock(false);
    return replied;
}

bool app_take_dirty(void)
{
    bool d = dirty;
    dirty = false;
    return d;
}

dash_led_timers_t *app_led_timers_locked(void)
{
    return &led_timers;
}

void app_text_alert_arrived(dash_msg_src_t src, const char *utf8, int64_t ts)
{
    dash_state_t *st = app_lock();
    dash_msg_push(st, src, DASH_MSG_INFO, "", utf8, ts);
    led_timers.muse_until_ms = esp_timer_get_time() / 1000 + 4800;
    app_unlock(true);
}

void app_agent_arrived(const dash_muse_msg_t *m, int64_t ts)
{
    dash_state_t *st = app_lock();
    dash_msg_push(st, (dash_msg_src_t)m->src, (dash_msg_kind_t)m->kind, m->project, m->text, ts);
    led_timers.agent_until_ms = esp_timer_get_time() / 1000 + (m->kind == DASH_MSG_DONE ? 5000 : 6000);
    led_timers.agent_kind = m->kind;
    led_timers.agent_src = m->src;
    app_unlock(true);
}

static struct {
    char id[DASH_COVER_ID_LEN + 1];
    uint16_t *px; /* owned here until the UI task takes it */
} cover_slot;

void app_cover_publish(const char *id, uint16_t *px)
{
    app_lock();
    uint16_t *stale = cover_slot.px;
    snprintf(cover_slot.id, sizeof(cover_slot.id), "%s", id);
    cover_slot.px = px;
    app_unlock(true);
    heap_caps_free(stale); /* never picked up: a newer cover replaced it */
}

bool app_cover_take(char id[DASH_COVER_ID_LEN + 1], uint16_t **px)
{
    if (!cover_slot.px) return false; /* a racy peek; the lock decides */
    app_lock();
    *px = cover_slot.px;
    memcpy(id, cover_slot.id, DASH_COVER_ID_LEN + 1);
    cover_slot.px = NULL;
    app_unlock(false);
    return *px != NULL;
}

bool app_music_arrived(const char *payload, size_t len, int64_t now, bool replayed)
{
    static dash_music_t m; /* off the MQTT task stack */
    int64_t sent_ts;
    if (!dash_music_parse(payload, len, now, &m, &sent_ts)) return false;
    if (replayed && m.playing && !dash_music_replay_ok(sent_ts, now)) return false;
    dash_state_t *st = app_lock();
    st->mac_music = m;
    dash_player_now_playing(&st->player, &st->mac_music, now, &st->music); /* a newer push beats a paused record */
    app_unlock(true);
    return true;
}

void app_request_lang(dash_lang_t lang)
{
    lang_requested = lang;
    lang_pending = true;
}

bool app_take_lang_request(dash_lang_t *out)
{
    if (!lang_pending) {
        return false;
    }
    lang_pending = false;
    *out = lang_requested;
    return true;
}

/* --- demo fixtures (same files the simulator uses) --- */
extern const char fx_ok_start[] asm("_binary_1_ok_json_start");
extern const char fx_ok_end[] asm("_binary_1_ok_json_end");
extern const char fx_failed_start[] asm("_binary_2_gh_failed_json_start");
extern const char fx_failed_end[] asm("_binary_2_gh_failed_json_end");
extern const char fx_running_start[] asm("_binary_3_gh_running_json_start");
extern const char fx_running_end[] asm("_binary_3_gh_running_json_end");
extern const char fx_down_start[] asm("_binary_4_server_down_json_start");
extern const char fx_down_end[] asm("_binary_4_server_down_json_end");
extern const char fx_flight_start[] asm("_binary_9_flight_json_start");
extern const char fx_flight_end[] asm("_binary_9_flight_json_end");
extern const char fx_health_start[] asm("_binary_20_health_json_start");
extern const char fx_health_end[] asm("_binary_20_health_json_end");

bool app_demo_load(const char *name)
{
    const char *start = NULL, *end = NULL;
    if (!strcmp(name, "ok")) {
        start = fx_ok_start, end = fx_ok_end;
    } else if (!strcmp(name, "gh_failed")) {
        start = fx_failed_start, end = fx_failed_end;
    } else if (!strcmp(name, "gh_running")) {
        start = fx_running_start, end = fx_running_end;
    } else if (!strcmp(name, "server_down")) {
        start = fx_down_start, end = fx_down_end;
    } else if (!strcmp(name, "flight")) {
        start = fx_flight_start, end = fx_flight_end;
    } else if (!strcmp(name, "health")) {
        start = fx_health_start, end = fx_health_end;
    }
    if (!start) {
        return false;
    }
    dash_state_t *st = app_lock();
    bool ok = dash_model_parse(st, start, (size_t)(end - start));
    if (ok) {
        int64_t now = time(NULL);
        if (st->health.configured) {
            int64_t shift = now-st->health.fetched_at;
            st->health.fetched_at = now;
            st->health.since += shift;
            if (st->health.weight_at) st->health.weight_at += shift;
            st->health.day = dash_local_day(now);
            for (int i = 0; i < DASH_HEALTH_METRICS; ++i)
                if (st->health.source_at[i]) st->health.source_at[i] += shift;
        }
        memset(&st->flights, 0, sizeof(st->flights));
        dash_proxy_init(&st->proxy);
        if (dash_flights_parse(&st->flights, start, (size_t)(end-start))) {
            st->flights.fetched_at = now;
            for (int i = 0; i < st->flights.count; ++i) st->flights.aircraft[i].observed_at = now;
        }
        st->generated_at = now; /* fixtures carry a fixed date; make them look fresh */
        st->fetch_failures = 0;
        for (int i = 0; i < st->server_count; ++i) {
            if (st->servers[i].ever_reported) {
                st->servers[i].reported_at = now - (st->servers[i].online ? 5 : 420);
            }
        }
        demo_fixture = start;
        demo_fixture_len = (size_t)(end - start);
        demo = true;
    }
    app_unlock(ok);
    return ok;
}

void app_demo_off(void)
{
    dash_state_t *st = app_lock();
    demo = false;
    demo_fixture = NULL;
    demo_fixture_len = 0;
    st->have_hub = false;
    st->run_count = st->server_count = st->event_count = st->mi_count = 0;
    st->have_mi = false;
    dash_health_init(&st->health);
    memset(&st->flights, 0, sizeof(st->flights));
    dash_proxy_init(&st->proxy);
    app_unlock(true);
    app_notify_token_changed(); /* wake the fetch task */
}

bool app_demo_active(void)
{
    return demo;
}

static volatile bool mirror_req_pending, mirror_req_on, mirror_on;
/* Touch events queue up so a burst of serial TOUCH commands is replayed in order. */
#define TOUCH_Q 32
static struct {
    int16_t x, y;
    bool pressed;
} touch_q[TOUCH_Q];
static volatile unsigned touch_head, touch_tail;
static int touch_x, touch_y;
static bool touch_pressed;

void app_mirror_request(bool on)
{
    mirror_req_on = on;
    mirror_req_pending = true;
}

bool app_mirror_take_request(bool *on)
{
    if (!mirror_req_pending) {
        return false;
    }
    mirror_req_pending = false;
    *on = mirror_req_on;
    return true;
}

static volatile int64_t fetch_ok_ms;

void app_fetch_ok_now(void)
{
    fetch_ok_ms = esp_timer_get_time() / 1000;
}

int64_t app_fetch_ok_age_ms(void)
{
    return fetch_ok_ms ? esp_timer_get_time() / 1000 - fetch_ok_ms : -1;
}

void app_mirror_set_active(bool on)
{
    mirror_on = on;
}

bool app_mirror_active(void)
{
    return mirror_on;
}

void app_touch_set(int x, int y, bool pressed)
{
    unsigned next = (touch_head + 1) % TOUCH_Q;
    if (next == touch_tail) {
        return; /* full: drop */
    }
    touch_q[touch_head].x = (int16_t)x;
    touch_q[touch_head].y = (int16_t)y;
    touch_q[touch_head].pressed = pressed;
    touch_head = next;
}

bool app_touch_get(int *x, int *y, bool *pressed)
{
    if (touch_tail != touch_head) {
        touch_x = touch_q[touch_tail].x;
        touch_y = touch_q[touch_tail].y;
        touch_pressed = touch_q[touch_tail].pressed;
        touch_tail = (touch_tail + 1) % TOUCH_Q;
    }
    *x = touch_x;
    *y = touch_y;
    *pressed = touch_pressed;
    return touch_tail != touch_head; /* more queued */
}

static char mi_req_dev[16];
static int mi_req_on, mi_req_bri;
static int64_t mi_req_ms;
static volatile bool mi_req_pending;

void app_request_mi(const char *dev, int on, int bri)
{
    app_lock(); /* reuse the state mutex for the small request */
    snprintf(mi_req_dev, sizeof(mi_req_dev), "%s", dev);
    mi_req_on = on;
    mi_req_bri = bri;
    mi_req_ms = esp_timer_get_time() / 1000;
    mi_req_pending = true;
    app_unlock(false);
    app_fetch_wake();
}

bool app_take_mi_request(char *dev, size_t n, int *on, int *bri, int *wait_ms)
{
    if (!mi_req_pending) {
        return false;
    }
    app_lock();
    mi_req_pending = false;
    const int64_t age = esp_timer_get_time() / 1000 - mi_req_ms;
    bool fresh = age < 15000;
    *wait_ms = (int)age;
    snprintf(dev, n, "%s", mi_req_dev);
    *on = mi_req_on;
    *bri = mi_req_bri;
    app_unlock(false);
    return fresh;
}

static char cat_req[64];
static volatile bool cat_req_pending;
static char ui_req[300];
static volatile bool ui_req_pending;

void app_ui_request(const char *line)
{
    app_lock();
    snprintf(ui_req, sizeof(ui_req), "%s", line);
    ui_req_pending = true;
    app_unlock(false);
}

bool app_take_ui_request(char *out, size_t n)
{
    if (!ui_req_pending) return false;
    app_lock();
    snprintf(out, n, "%s", ui_req);
    ui_req_pending = false;
    app_unlock(false);
    return true;
}

void app_cat_request(const char *args)
{
    app_lock(); /* reuse the state mutex for the small buffer */
    snprintf(cat_req, sizeof(cat_req), "%s", args);
    cat_req_pending = true;
    app_unlock(false);
}

bool app_take_cat_request(char *out, size_t n)
{
    if (!cat_req_pending) {
        return false;
    }
    app_lock();
    snprintf(out, n, "%s", cat_req);
    cat_req_pending = false;
    app_unlock(false);
    return true;
}

#define FLAG_FUNCS(name)                                                                           \
    void app_notify_##name##_changed(void) { name##_changed = true; }                             \
    bool app_take_##name##_changed(void)                                                           \
    {                                                                                              \
        bool v = name##_changed;                                                                   \
        name##_changed = false;                                                                    \
        return v;                                                                                  \
    }
FLAG_FUNCS(token)
FLAG_FUNCS(bemfa)
FLAG_FUNCS(led)

/* --- NVS --- */
static esp_err_t open_ns(const char *ns, nvs_open_mode_t mode, nvs_handle_t *h)
{
    if (!campus_net_storage_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    return nvs_open_from_partition(CAMPUS_NVS_PARTITION, ns, mode, h);
}

esp_err_t app_nvs_get_str(const char *ns, const char *key, char *out, size_t n)
{
    nvs_handle_t h;
    esp_err_t err = open_ns(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_str(h, key, out, &n);
        nvs_close(h);
    }
    if (err != ESP_OK && n) {
        out[0] = '\0';
    }
    return err;
}

esp_err_t app_nvs_set_str(const char *ns, const char *key, const char *value)
{
    nvs_handle_t h;
    esp_err_t err = open_ns(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, key, value);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}

esp_err_t app_nvs_erase(const char *ns, const char *key)
{
    nvs_handle_t h;
    esp_err_t err = open_ns(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_key(h, key);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}

esp_err_t app_nvs_get_u32(const char *ns, const char *key, uint32_t *out)
{
    nvs_handle_t h;
    esp_err_t err = open_ns(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_u32(h, key, out);
        nvs_close(h);
    }
    return err;
}

esp_err_t app_nvs_get_blob(const char *ns, const char *key, void *out, size_t *len)
{
    nvs_handle_t h;
    esp_err_t err = open_ns(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_blob(h, key, out, len);
        nvs_close(h);
    }
    return err;
}

esp_err_t app_nvs_set_blob(const char *ns, const char *key, const void *data, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = open_ns(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, key, data, len);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}

esp_err_t app_nvs_set_u32(const char *ns, const char *key, uint32_t value)
{
    nvs_handle_t h;
    esp_err_t err = open_ns(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u32(h, key, value);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}
