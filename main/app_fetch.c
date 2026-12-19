/*
 * Polls the hub (/api/device/status) over HTTPS with a pinned certificate, and
 * sends Mi Home control requests (/api/device/mi) on the same task, one at a time.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "campus_net.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

extern const char hub_pem_start[] asm("_binary_hub_pem_start");

#define BODY_MAX 8192

static char *body; /* fetch task only, also used by the OTA polls */
static TaskHandle_t fetch_handle;

unsigned app_fetch_stack_free(void)
{
    TaskHandle_t task = fetch_handle;
    return task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0;
}

void app_fetch_wake(void)
{
    TaskHandle_t task = fetch_handle;
    if (task) xTaskNotifyGive(task); /* ends the idle wait below at once */
}

static void wipe(void *p, size_t n)
{
    volatile unsigned char *b = p;
    while (n--) {
        *b++ = 0;
    }
}

/* One kept-alive HTTPS connection carries every small hub request, so a poll
 * costs a round trip instead of a ~1 s TLS handshake. Fetch task only. OTA
 * images and records keep their own clients. A hub that answers HTTP/1.0 (or
 * "Connection: close") simply gets a new connection each time, as before. */
static esp_http_client_handle_t hub;
static bool hub_open; /* the last reply left the connection open for reuse */

static esp_err_t hub_event(esp_http_client_event_t *ev)
{
    if (ev->event_id == HTTP_EVENT_ON_CONNECTED) app_perf_hub_connect();
    return ESP_OK;
}

#if CONFIG_SPIRAM_USE_MALLOC
_Static_assert(DASH_HTTP_RX_BUF > CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL, "receive buffer must go to PSRAM");
#endif

/* Offline (its socket is dead by then anyway) and before an OTA image download.
 * The TLS handle (~2.9 KiB) is internal heap; the receive buffer is PSRAM. */
void app_hub_close(void)
{
    if (hub) esp_http_client_cleanup(hub);
    hub = NULL;
    hub_open = false;
}

static void hub_header(const char *key, const char *value)
{
    if (value) esp_http_client_set_header(hub, key, value);
    else esp_http_client_delete_header(hub, key); /* left over from another request, if any */
}

/* One request on the current connection. *unsent: the connection failed before
 * any of the reply arrived (closed or reset, not a timeout). */
static int hub_attempt(const char *post, int post_len, char *out, int cap, int *len, bool *unsent)
{
    *len = 0;
    *unsent = false;
    if (esp_http_client_open(hub, post_len) != ESP_OK ||
        (post && esp_http_client_write(hub, post, post_len) != post_len)) {
        *unsent = true;
        hub_open = false;
        esp_http_client_close(hub);
        return -1;
    }
    int64_t declared_len = esp_http_client_fetch_headers(hub);
    int status = esp_http_client_get_status_code(hub);
    if (declared_len == ESP_FAIL && status < 0) *unsent = true;
    if (declared_len > cap || declared_len < 0) status = -1;
    int n;
    while (status >= 0 && *len < cap &&
           (n = esp_http_client_read(hub, out + *len, cap - *len)) > 0) {
        *len += n;
    }
    if (status >= 0 && !esp_http_client_is_complete_data_received(hub)) status = -1;
    /* Keep it only after a whole reply the hub did not ask to close. */
    hub_open = status >= 0 && esp_http_client_is_persistent_connection(hub);
    if (!hub_open) esp_http_client_close(hub);
    return status;
}

/* GET (post == NULL) or POST a JSON body. Returns HTTP status (or -1 on transport
 * error); the reply lands in body/len. */
int app_hub_json(const char *url, const char *token, const char *post, char *out, int cap, int *len)
{
    const int64_t started_us = esp_timer_get_time();
    int timeout_ms = (!strcmp(url, DASH_HUB_FLIGHTS_URL) || !strcmp(url, DASH_HUB_PROXY_URL)) ? 5000 : 10000;
    if (!strncmp(url, DASH_HUB_ACTIONS_URL "?", sizeof(DASH_HUB_ACTIONS_URL "?") - 1)) timeout_ms = 6000;
    if (!hub) {
        esp_http_client_config_t cfg = {
            .url = url,
            .cert_pem = hub_pem_start,
            .common_name = DASH_HUB_CN,
            .timeout_ms = timeout_ms,
            .buffer_size = DASH_HTTP_RX_BUF,
            .disable_auto_redirect = true,
            .event_handler = hub_event,
        };
        hub = esp_http_client_init(&cfg);
        hub_open = false;
    }
    *len = 0;
    out[0] = '\0';
    if (!hub || esp_http_client_set_url(hub, url) != ESP_OK) { /* same host: keeps the connection */
        app_perf_hub_done((uint32_t)((esp_timer_get_time() - started_us) / 1000), false);
        return -1;
    }
    esp_http_client_set_method(hub, post ? HTTP_METHOD_POST : HTTP_METHOD_GET);
    esp_http_client_set_timeout_ms(hub, timeout_ms);
    char auth[96];
    snprintf(auth, sizeof(auth), "Bearer %s", token);
    hub_header("Authorization", auth);
    wipe(auth, sizeof(auth));
    hub_header("Accept", "application/json");
    /* Piggyback non-sensitive capacity counters on the existing status poll.
     * This lets the 24-hour check continue after the USB cable is disconnected. */
    const bool status_poll = !strcmp(url, DASH_HUB_STATUS_URL);
    char heap_free[12], heap_min[12], uptime[24], boot[128];
    if (status_poll) {
        snprintf(heap_free, sizeof(heap_free), "%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        snprintf(heap_min, sizeof(heap_min), "%u", (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
        snprintf(uptime, sizeof(uptime), "%lld", (long long)(esp_timer_get_time()/1000000));
        /* Reset reason + boot counters: the hub keeps them as a timeline (./esp.sh devlog). */
        app_boot_header(boot, sizeof(boot));
    }
    hub_header("X-Dash-Heap-Free", status_poll ? heap_free : NULL);
    hub_header("X-Dash-Heap-Min", status_poll ? heap_min : NULL);
    hub_header("X-Dash-Uptime", status_poll ? uptime : NULL);
    hub_header("X-Dash-Boot", status_poll ? boot : NULL);
    const int post_len = post ? (int)strlen(post) : 0;
    hub_header("Content-Type", post ? "application/json" : NULL);

    int status = -1;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool reused = hub_open;
        bool unsent;
        status = hub_attempt(post, post_len, out, cap, len, &unsent);
        /* Only a kept connection that turned out closed before any reply (the hub
         * restarted or dropped it) is retried, once, on a new connection: the hub
         * never saw that request, so a Mi tap or OTA report cannot run twice. */
        if (!(reused && unsent)) break;
        app_perf_hub_retry();
    }
    out[*len] = '\0';
    app_perf_hub_done((uint32_t)((esp_timer_get_time() - started_us) / 1000), status >= 0);
    return status;
}

typedef enum { FETCH_STATUS, FETCH_PROXY, FETCH_FLIGHTS } fetch_kind_t;

/* Parse in PSRAM so the UI, LED and extension tasks only wait for the commit.
 * The three replies update independent fields. Fetch task only. */
static bool parse_reply(fetch_kind_t kind, size_t len)
{
    static dash_state_t *copy; /* PSRAM, kept */
    if (!copy) copy = heap_caps_malloc(sizeof(*copy), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!copy && kind == FETCH_PROXY) return false;
    dash_state_t *st = app_lock();
    if (!copy) { /* retain the existing fallback for status and flights */
        bool ok = !app_demo_active() && (kind == FETCH_FLIGHTS ? dash_flights_parse(&st->flights, body, len)
                                                              : dash_model_parse(st, body, len));
        app_unlock(ok);
        return ok;
    }
    if (kind == FETCH_STATUS) *copy = *st;
    app_unlock(false);
    bool ok;
    switch (kind) {
    case FETCH_STATUS: ok = dash_model_parse(copy, body, len); break;
    case FETCH_PROXY: ok = dash_proxy_parse(&copy->proxy, body, len); break;
    case FETCH_FLIGHTS: ok = dash_flights_parse(&copy->flights, body, len); break;
    default: return false;
    }
    st = app_lock();
    ok = ok && !app_demo_active(); /* DEMO began meanwhile: its fixture stays */
    if (ok) {
        switch (kind) {
        case FETCH_STATUS: dash_model_commit_hub(st, copy); break;
        case FETCH_PROXY: st->proxy = copy->proxy; break;
        case FETCH_FLIGHTS: st->flights = copy->flights; break;
        }
    }
    app_unlock(ok);
    return ok;
}

static int hub_request(const char *url, const char *token, const char *post, int *len)
{
    return app_hub_json(url, token, post, body, BODY_MAX, len);
}

static void fetch_action_detail(const char *token)
{
    dash_action_query_t query;
    uint32_t seq;
    if (!app_take_action_request(&query, &seq)) return;

    int len = 0, status = -1;
    if (token && !app_demo_active()) {
        char url[200];
        snprintf(url, sizeof(url), DASH_HUB_ACTIONS_URL "?run_id=%lld&attempt=%d&jobs_page=%d&job_id=%lld&steps_page=%d",
                 (long long)query.run_id, query.attempt, query.jobs_page, (long long)query.job_id, query.steps_page);
        status = hub_request(url, token, NULL, &len);
    }
    app_finish_action_request(seq, status == 200 ? body : NULL, (size_t)len);
}

/* Demo mode has no hub: flip the demo state so the 米家 page still reacts. */
static void mi_demo(const char *dev, int on, int bri)
{
    dash_state_t *st = app_lock();
    for (int i = 0; i < st->mi_count; ++i) {
        dash_mi_dev_t *d = &st->mi[i];
        if (!strcmp(d->id, dev)) {
            if (on >= 0) {
                d->on = on != 0;
            }
            if (bri > 0) {
                d->bri = (int8_t)bri;
            }
        }
    }
    app_unlock(true);
}

static void mi_control(const char *token, const char *dev, int on, int bri, int wait_ms)
{
    if (app_demo_active()) {
        mi_demo(dev, on, bri);
        return;
    }
    char req[96];
    int n = snprintf(req, sizeof(req), "{\"dev\":\"%.15s\"", dev);
    if (on >= 0) {
        n += snprintf(req + n, sizeof(req) - n, ",\"on\":%s", on ? "true" : "false");
    }
    if (bri > 0) {
        n += snprintf(req + n, sizeof(req) - n, ",\"bri\":%d", bri > 100 ? 100 : bri);
    }
    snprintf(req + n, sizeof(req) - n, "}");
    int len = 0;
    int64_t t0 = esp_timer_get_time();
    int status = hub_request(DASH_HUB_MI_URL, token, req, &len);
    int ms = (int)((esp_timer_get_time() - t0) / 1000);
    bool ok = false;
    if (status == 200) {
        dash_state_t *st = app_lock();
        ok = dash_model_parse_mihome(st, body, (size_t)len);
        app_unlock(ok);
    }
    printf("dash: mi %s on=%d bri=%d http=%d wait_ms=%d ms=%d%s\n", dev, on, bri, status, wait_ms, ms,
           ok ? "" : " (failed)");
}

static bool cover_hash_ok(const uint16_t *px, const char *id)
{
    uint8_t sum[32];
    size_t n = 0;
    char hex[2 * 8 + 1];
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)px, DASH_COVER_BYTES, sum, sizeof(sum), &n) != PSA_SUCCESS ||
        n != sizeof(sum)) {
        return false;
    }
    app_hex(sum, 8, hex); /* the id is the first 16 hex digits */
    return !memcmp(hex, id, DASH_COVER_ID_LEN);
}

/* Downloads the cover the current song names, once per id. The UI keeps the last cover, so a
 * song from the same album needs nothing. Failures back off up to 5 minutes and keep trying
 * while the song is shown: the Mac script uploads the cover again within the hour. */
static void fetch_cover(const char *token)
{
    static char done[DASH_COVER_ID_LEN + 1], trying[DASH_COVER_ID_LEN + 1];
    static unsigned attempts;
    static int64_t next_try_ms;
    char want[DASH_COVER_ID_LEN + 1] = "";
    dash_state_t *st = app_lock();
    if (dash_music_showable(&st->music, time(NULL))) memcpy(want, st->music.cover, sizeof(want));
    app_unlock(false);
    if (!want[0] || !strcmp(want, done)) return;
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (strcmp(want, trying)) {
        memcpy(trying, want, sizeof(trying));
        attempts = 0;
        next_try_ms = 0;
    }
    if (now_ms < next_try_ms) return;
    uint16_t *px = app_malloc_prefer_psram(DASH_COVER_BYTES + 1); /* app_hub_json() adds a NUL */
    int len = 0, http = -1;
    const char *error = "nomem";
    if (px) {
        char url[sizeof(DASH_HUB_COVER_URL) + DASH_COVER_ID_LEN];
        snprintf(url, sizeof(url), DASH_HUB_COVER_URL "%s", want);
        http = app_hub_json(url, token, NULL, (char *)px, DASH_COVER_BYTES, &len);
        error = http != 200 || len != DASH_COVER_BYTES ? "failed" : cover_hash_ok(px, want) ? NULL : "hash";
    }
    if (!error) {
        app_cover_publish(want, px); /* the UI task owns it now */
        memcpy(done, want, sizeof(done));
        attempts = 0;
    } else {
        heap_caps_free(px);
        ++attempts;
        int64_t wait = 10000LL * attempts;
        next_try_ms = now_ms + (wait > 300000 ? 300000 : wait);
    }
    printf("dash: cover %s http=%d bytes=%d\n", error ? error : "ok", http, len);
}

void fetch_task(void *arg)
{
    char token[80] = "";
    bool token_loaded = false;
    bool warned_no_token = false;
    char mi_dev[16];
    int mi_on, mi_bri, mi_wait;
    int64_t next_status = 0, next_proxy = 0, next_flight = 0, next_calendar = 0;
    int64_t next_body_retry = 0;
    fetch_handle = xTaskGetCurrentTaskHandle();
    for (;;) {
        app_boot_count(); /* offline too: a board that brownout-loops never reaches the hub */
        if (!campus_net_wait_online(500)) {
            app_hub_close();
            fetch_action_detail(NULL);
            continue;
        }
        app_muse_poll(); /* Bemfa MQTT: independent of the hub token and DEMO */
        bool token_changed = app_take_token_changed();
        if (!token_loaded || token_changed) {
            app_nvs_get_str("dash", "token", token, sizeof(token));
            token_loaded = campus_net_storage_ready();
            next_status = next_proxy = next_flight = 0;
            next_calendar = 0;
        }
        if (app_demo_active()) {
            fetch_action_detail(NULL);
            if (app_take_mi_request(mi_dev, sizeof(mi_dev), &mi_on, &mi_bri, &mi_wait)) {
                mi_demo(mi_dev, mi_on, mi_bri);
            }
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
            continue;
        }
        if (!token[0]) {
            fetch_action_detail(NULL);
            if (!warned_no_token) {
                printf("dash: no hub token yet (run: campus.py token)\n");
                warned_no_token = true;
            }
            vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }
        warned_no_token = false;

        if (!body) {
            int64_t now_ms = esp_timer_get_time() / 1000;
            if (now_ms >= next_body_retry) {
                body = app_malloc_prefer_psram(BODY_MAX + 1);
                if (!body) {
                    next_body_retry = now_ms + DASH_FETCH_PERIOD_MS;
                    printf("dash: cannot allocate HTTPS response buffer, retrying in 30 s\n");
                }
            }
            if (!body) {
                fetch_action_detail(NULL);
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }
        }

        app_ota_poll(token, body, BODY_MAX);
        app_ext_ota_poll(token, body, BODY_MAX);

        if (app_take_mi_request(mi_dev, sizeof(mi_dev), &mi_on, &mi_bri, &mi_wait)) {
            mi_control(token, mi_dev, mi_on, mi_bri, mi_wait);
        }
        app_player_fetch(token, body, BODY_MAX); /* Kiki's records: library, and a song to send */
        fetch_cover(token);
        int64_t now_ms = esp_timer_get_time() / 1000;
        int32_t day;
        uint16_t offset;
        uint32_t seq;
        bool calendar_pending = app_take_calendar_request(&day, &offset, &seq);
        if ((calendar_pending || now_ms >= next_calendar) && time(NULL) >= 1700000000) {
            if (!day) day = dash_local_day(time(NULL));
            time_t local_day = (time_t)((int64_t)day*86400);
            struct tm tm;
            gmtime_r(&local_day, &tm);
            char url[180], date[16];
            strftime(date, sizeof(date), "%Y-%m-%d", &tm);
            snprintf(url, sizeof(url), DASH_HUB_CALENDAR_URL "?day=%s&offset=%u", date, (unsigned)offset);
            int calendar_len = 0;
            int http = hub_request(url, token, NULL, &calendar_len);
            dash_state_t *s = app_lock();
            bool current = app_calendar_current_locked(seq) && !app_demo_active();
            bool success = current && http == 200 && dash_calendar_parse(&s->calendar, body, (size_t)calendar_len);
            if (current) {
                if (success) s->calendar.fetch_failures = 0;
                else ++s->calendar.fetch_failures;
            }
            app_unlock(current);
            printf("dash: calendar %s http=%d bytes=%d\n", !current ? "superseded" : success ? "ok" : "failed", http, calendar_len);
            next_calendar = esp_timer_get_time()/1000+(success ? 60000 : 10000);
            /* Keep the normal status/flight deadlines: an agenda request must
         * not starve the other endpoints, even during rapid date selections. */
            now_ms = esp_timer_get_time()/1000;
        }
        fetch_kind_t kind;
        const char *url;
        if (now_ms >= next_status) {
            kind = FETCH_STATUS;
            url = DASH_HUB_STATUS_URL;
        } else if (now_ms >= next_proxy) {
            kind = FETCH_PROXY;
            url = DASH_HUB_PROXY_URL;
        } else if (now_ms >= next_flight) {
            kind = FETCH_FLIGHTS;
            url = DASH_HUB_FLIGHTS_URL;
        } else {
            fetch_action_detail(token);
            /* Idle: a Mi tap, agenda day, Actions job or record wakes this early. */
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
            continue;
        }

        int len = 0;
        int64_t t0 = esp_timer_get_time();
        int status = hub_request(url, token, NULL, &len);
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        const bool ok = status == 200 && !app_demo_active() && parse_reply(kind, (size_t)len);
        dash_state_t *st = app_lock();
        if (kind == FETCH_PROXY) {
            if (!ok && !app_demo_active()) ++st->proxy.fetch_failures;
        } else if (kind == FETCH_FLIGHTS) {
            if (ok) st->flights.fetch_failures = 0;
            else if (!app_demo_active()) ++st->flights.fetch_failures;
        } else if (ok) {
            st->fetch_failures = 0;
            st->last_fetch_ok = time(NULL);
            app_fetch_ok_now();
        } else if (!app_demo_active()) {
            st->fetch_failures++;
        }
        int runs = st->run_count, servers = st->server_count;
        int aircraft = st->flights.count;
        app_unlock(true);
        if (kind == FETCH_STATUS) app_ota_hub_result(status, ok);
        if (kind == FETCH_PROXY) {
            printf("dash: proxy %s http=%d bytes=%d ms=%d\n", ok ? "ok" : "failed", status, len, ms);
        } else if (kind == FETCH_FLIGHTS) {
            printf("dash: flights %s http=%d bytes=%d ms=%d aircraft=%d\n", ok ? "ok" : "failed",
                   status, len, ms, aircraft);
        } else if (ok) {
            printf("dash: fetch ok http=200 bytes=%d ms=%d runs=%d servers=%d\n", len, ms, runs,
                   servers);
        } else {
            printf("dash: fetch failed http=%d bytes=%d ms=%d%s\n", status, len, ms,
                   status == 401 ? " (token rejected)" : "");
        }

        int64_t done_ms = esp_timer_get_time() / 1000;
        switch (kind) {
        case FETCH_STATUS: next_status = done_ms + (ok ? DASH_FETCH_PERIOD_MS : 10000); break;
        case FETCH_PROXY: next_proxy = done_ms + (ok ? DASH_PROXY_PERIOD_MS : 10000); break;
        case FETCH_FLIGHTS: next_flight = done_ms + DASH_FLIGHT_PERIOD_MS; break;
        }
        fetch_action_detail(token);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
