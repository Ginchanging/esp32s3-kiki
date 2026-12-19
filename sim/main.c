/*
 * macOS simulator for the ESP32-S3 desk dashboard.
 *
 * Interactive:  dash_sim [fixtures/ok.json] [--lang zh|en] [--tool pomodoro|calendar|sit|health|arcade|sign|music|wifi] [--sit-demo] [--spectrum]
 *   mouse = touch (tap Kiki = meow, long-press Kiki = pomodoro), drag to swipe pages,
 *           drag up on the room = Tools, drag down on the Tools menu = room,
 *           drag down on the room = control center (brightness, volume, mute)
 *   1..9  load the Nth fixture in the same folder      <- / ->  previous / next page (wraps)
 *   s / f / x  CI passed / failed / started            d / u   server down / back up
 *   m     Muse alert                                    p       pomodoro start/pause
 *   t     routine clock +1 h      c  next activity      0       automatic activity/time
 *   n     night on/off            l  中文 / English     r       reload the fixture
 *   a / b / e  AI agent push: done / needs you / error (agent-bemfa-notify)
 *   w     Mi Home: the washer finishes            v     flyover demo (labelled)
 *   y / Y Kiki's diary / weekly report (normally written at 23:00, weekly on Sundays)
 *   [ / ] knob: turn (page context)    { / }  knob: press + turn (pages)
 *   k / K knob: context click / long press (pomodoro)
 *         in Wifi, turn to open Spectrum and select channels; click to go back
 *   g     Now Playing on/off                      z       cycle the status sign (Tools > Status)
 *   G     labelled demo cover on/off (tap the music stage for the full-screen player)
 *   j     Kiki's records: play / pause the demo list on the (pretend) extension speaker
 *   down / up  open / close the control center   ([ ] = volume, { } = brightness while open)
 *   o     focus: off -> quiet -> sleep (screen off; a click or key lights it for 30 s)
 *   O     full-screen clock on/off (<- / -> or [ / ] cycles styles while open)
 *   q     quit
 *   A second small window shows the virtual status LED.
 *
 * Headless screenshot (no window):
 *   dash_sim --shot out.bmp --fixture f.json [--page N] [--lang zh|en] [--now EPOCH]
 *            [--tool pomodoro|calendar|sit|health|arcade|sign|music|wifi]  (--page 3 opens the toolbox)
 *            [--proxy-tab 0|1|2] [--proxy-event]  (--page 7 opens proxy chain monitoring)
 *            [--muse "text"] [--iphone "text"] [--event] [--scale 2] [--act N] [--night] [--react N]
 *            [--look name] [--ms N]   (--ms: let animations run N ms before the shot)
 *            [--sit-demo]             (labelled desk-break animation)
 *            [--music "title - artist" | '{"p":1,"t":...}']  (Now Playing, as pushed to kikimusic)
 *            [--cover demo|file.rgb565]  (its cover: labelled demo, or 200x200 RGB565 from
 *                                         scripts/now_playing.py --save-cover)
 *            [--player demo|empty|wait|fail|none|old|playing:N|paused:N|loading:N]
 *                                     (Kiki's records: demo list, speaker state; N = 1-based song)
 *            [--sign dnd|onair|brb|sleep|custom:<text>]      (full-screen status sign)
 *            [--mi-done]              (Mi Home washer-done message + popup)
 *            [--diary day|week]       (Kiki's diary + popup)
 *            [--wifi-fault auth:5]    (Wi-Fi tool offline explanation, <stage>:<reason>)
 *            [--spectrum]            (opens Wifi > Spectrum with 62 synthetic rows)
 *            [--ext-ota 42|reboot|done|failed|rolled|mismatch|old]  (extension firmware line)
 *            [--hotspot-alert new|away]  (hotspot alert message + popup)
 *            [--knob 'turn:1;wait:150;turn:-1;wait:150;turn:1;wait:150;turn:-1']
 *              click|long|release|turn:N|hold:N|wait:MS, separated by semicolons
 *            [--cc] [--volume 0..100] [--muted] [--brightness 10..100] [--no-speaker]
 *            [--focus quiet|sleep] [--sleep-window HH:MM-HH:MM]  (no automatic sleep without it)
 *            [--clock 0..6]           (open full-screen clock in style 0..6)
 *                                     (control center, opened before --knob/--swipe run)
 *            [--swipe 'x0,y0,x1,y1;tap:x,y,n;hold:x,y,MS;wait:MS;muse;lang;ota;ota-clear']  (fake finger; prints pages,
 *                                      tools and whether the control center is open)
 *
 * Fixtures are hub JSON (/api/device/status) plus an optional "_sim" object
 * describing device-side state (Wi-Fi, MQTT, sensor, Muse history, now, ext_link).
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "cJSON.h"
#include "dash_model.h"
#include "dash_ui.h"
#include "lvgl.h"

#if DASH_LV_SIM
#include LV_SDL_INCLUDE_PATH
#endif

static dash_state_t state;
static dash_event_cursor_t cursor;
static dash_led_timers_t led_timers;
static int64_t fixture_now;      /* "now" from the fixture, 0 = real clock */
static int64_t fixture_loaded_ms; /* wall ms when the fixture was loaded */
static dash_sit_status_t fixture_sit = {.enabled = true, .range_cm = DASH_SIT_RANGE_CM};
static const char *const tool_names[DASH_TOOL_COUNT] = {"none", "pomodoro", "calendar", "sit", "health",
                                                        "arcade", "sign", "music", "wifi"};
static const char *const sign_names[DASH_SIGN_COUNT] = {"off", "dnd", "onair", "brb", "sleep", "custom"};
static const char *const sfx_names[DASH_SFX_COUNT] = {
    "none", "tick", "catch", "bonus", "miss", "win", "pet", "pomo_done",
};
static const char *music_arg, *sign_arg; /* --music "title - artist", --sign dnd | custom:<text> */
static const char *cover_arg;            /* --cover demo | file.rgb565 */
static bool sim_spectrum;                /* --spectrum opens Wifi > Spectrum */
static bool sim_proxy_event;
static int sim_proxy_tab;
static const char *player_arg;           /* --player: Kiki's records */

static void sim_sfx(dash_sfx_t sfx)
{
    printf("[sim] sfx=%s\n", (unsigned)sfx < DASH_SFX_COUNT ? sfx_names[sfx] : "?");
}

static void sim_arcade_save(uint32_t best)
{
    printf("[sim] arcade best=%u\n", (unsigned)best);
}

/* Control center levels (the board keeps them in NVS dash/sfx_vol, sfx_mute, lcd_bl). */
static int sim_volume = 50, sim_brightness = 100;
static bool sim_muted, sim_cc, sim_no_speaker; /* --no-speaker = _sim.ext_link false */

static void sim_volume_cb(int volume, bool muted, bool commit)
{
    printf("[sim] volume=%d muted=%d commit=%d\n", volume, muted, commit);
}

static void sim_brightness_cb(int percent, bool commit)
{
    printf("[sim] brightness=%d commit=%d\n", percent, commit);
}

/* Focus. The simulator has no automatic sleep unless --sleep-window asks for one, so
 * screenshots never depend on when they are taken. */
static const char *const focus_names[DASH_FOCUS_COUNT] = {"off", "quiet", "sleep"};
static int sim_focus = -1, sim_sleep_from = -1, sim_sleep_to = -1;
static int sim_clock = -1;

static void sim_clock_style_cb(int style)
{
    printf("[sim] clock_style=%d\n", style);
}

static void sim_focus_cb(const dash_focus_state_t *f)
{
    printf("[sim] focus manual=%s window=%02d:%02d-%02d:%02d until=%lld skip=%lld\n",
           focus_names[f->manual < DASH_FOCUS_COUNT ? f->manual : 0], f->from_min / 60, f->from_min % 60,
           f->to_min / 60, f->to_min % 60, (long long)f->manual_until, (long long)f->skip_until);
}

static void sim_focus_setup(void)
{
    dash_focus_state_t f;
    dash_focus_init(&f);
    f.from_min = f.to_min = 0;
    if (sim_sleep_from >= 0) {
        f.from_min = (uint16_t)sim_sleep_from;
        f.to_min = (uint16_t)sim_sleep_to;
    }
    dash_ui_focus_restore(&f);
    dash_ui_set_focus_cb(sim_focus_cb);
    dash_ui_set_clock_style_cb(sim_clock_style_cb);
}

static bool parse_window(const char *v)
{
    int h0, m0, h1, m1;
    if (sscanf(v, "%d:%d-%d:%d", &h0, &m0, &h1, &m1) != 4 || h0 < 0 || h0 > 23 || h1 < 0 || h1 > 23 ||
        m0 < 0 || m0 > 59 || m1 < 0 || m1 > 59) return false;
    sim_sleep_from = h0 * 60 + m0;
    sim_sleep_to = h1 * 60 + m1;
    return true;
}
static dash_wifi_status_t sim_wifi = {
    .paired = true, .have_profile = true, .online = true,
    .extension_known = true, .upstream = true, .list_valid = true, .count = 5,
    .clients = {{.is_main = true}, {.name = "iPhone"}, {.name = "Kikis-MacBook-Pro-14-inch-2026"},
                {.name = "iPad"}, {.mac = {0x02, 0x1a, 0x7c, 0x00, 0x3e, 0x91}}},
};
static cJSON *calendar_fixture;
static int64_t calendar_shot_now;
static bool calendar_update_queued;
static char *action_fixture;
static size_t action_fixture_len;
static struct {
    dash_action_query_t query;
    uint32_t seq;
    bool pending, queued;
} action_demo;
static const char *ota_demo;

static void apply_ota_demo(void)
{
    if (!ota_demo) return;
    state.ota.total = 100;
    state.ota.received = 42;
    if (!strncmp(ota_demo, "countdown:", 10)) {
        state.ota.phase = DASH_OTA_COUNTDOWN;
        state.ota.countdown = (uint8_t)atoi(ota_demo + 10);
    } else if (!strcmp(ota_demo, "success")) state.ota.phase = DASH_OTA_SUCCEEDED;
    else if (!strcmp(ota_demo, "failed")) state.ota.phase = DASH_OTA_FAILED;
    else if (!strcmp(ota_demo, "rollback")) state.ota.phase = DASH_OTA_ROLLED_BACK;
    else if (!strcmp(ota_demo, "validating")) state.ota.phase = DASH_OTA_VALIDATING;
    else if (!strcmp(ota_demo, "verifying")) state.ota.phase = DASH_OTA_VERIFYING;
    else state.ota.phase = DASH_OTA_DOWNLOADING;
}

#define SIM_FIXTURE_MAX 32
static char fixture_paths[SIM_FIXTURE_MAX][512];
static int fixture_count;
static int fixture_index = -1;

/* "_sim": {"pomo_week": [[days before now, count, minutes], ...]} -> the UI's pomodoro ring */
static void apply_pomo_week(const cJSON *sim, int64_t now)
{
    dash_pomo_day_t week[DASH_DAYS];
    memset(week, 0, sizeof(week));
    const cJSON *e;
    int32_t today = dash_local_day(now);
    int today_n = 0, today_min = 0;
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(sim, "pomo_week"))
    {
        int back = (int)cJSON_GetNumberValue(cJSON_GetArrayItem(e, 0));
        int n = (int)cJSON_GetNumberValue(cJSON_GetArrayItem(e, 1));
        int m = (int)cJSON_GetNumberValue(cJSON_GetArrayItem(e, 2));
        dash_pomo_week_put(week, today - back, n, m);
        if (back == 0) {
            today_n = n, today_min = m;
        }
    }
    dash_ui_pomo_week_restore(week);
    /* the UI's own day key for "today" (see local_yday in dash_ui.c) */
    time_t t = (time_t)(now + DASH_TZ_OFFSET_S);
    struct tm tm;
    gmtime_r(&t, &tm);
    dash_ui_pomo_restore(today_n, today_min, tm.tm_year * 400 + tm.tm_yday);
}

static int64_t wall_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int64_t sim_now(void)
{
    if (fixture_now) {
        return fixture_now + (wall_ms() - fixture_loaded_ms) / 1000;
    }
    return (int64_t)time(NULL);
}

static char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    if (buf) {
        buf[n] = '\0';
        *len = (size_t)n;
    }
    return buf;
}

static int name_index(const char *name, const char *const *choices, size_t count)
{
    if (name) {
        for (size_t i = 0; i < count; ++i) {
            if (!strcmp(name, choices[i])) return (int)i;
        }
    }
    return -1;
}

static void apply_sit_fixture(const cJSON *obj)
{
    static const char *const links[] = {"waiting", "live", "stale", "error"};
    static const char *const phases[] = {"idle", "entering", "present", "away"};
    fixture_sit = (dash_sit_status_t){.enabled = true, .range_cm = DASH_SIT_RANGE_CM};
    if (!cJSON_IsObject(obj)) return;
    int link = name_index(cJSON_GetStringValue(cJSON_GetObjectItem(obj, "link")), links, 4);
    int phase = name_index(cJSON_GetStringValue(cJSON_GetObjectItem(obj, "phase")), phases, 4);
    if (link >= 0) fixture_sit.link = (dash_sit_link_t)link;
    if (phase >= 0) fixture_sit.phase = (dash_sit_phase_t)phase;
    const cJSON *range = cJSON_GetObjectItem(obj, "range_cm");
    const cJSON *distance = cJSON_GetObjectItem(obj, "distance_cm");
    const cJSON *elapsed = cJSON_GetObjectItem(obj, "elapsed_s");
    if (cJSON_IsNumber(range) && range->valueint > 0 && range->valueint <= DASH_LD2402_MAX_CM)
        fixture_sit.range_cm = (uint16_t)range->valueint;
    if (cJSON_IsNumber(distance) && distance->valueint > 0 && distance->valueint <= DASH_LD2402_MAX_CM)
        fixture_sit.distance_cm = (uint16_t)distance->valueint;
    if (cJSON_IsNumber(elapsed) && elapsed->valueint > 0)
        fixture_sit.elapsed_s = (uint32_t)elapsed->valueint;
    fixture_sit.enabled = !cJSON_IsFalse(cJSON_GetObjectItem(obj, "enabled"));
    fixture_sit.reminded = cJSON_IsTrue(cJSON_GetObjectItem(obj, "reminded"));
}

/* Device-side state that the hub does not send. */
static void apply_sim_section(const char *json, size_t len)
{
    state.net = DASH_NET_ONLINE;
    snprintf(state.ip, sizeof(state.ip), "10.12.34.56");
    state.rssi = -58;
    state.clock_valid = true;
    state.mqtt_configured = true;
    state.mqtt_connected = true;
    state.sensor_valid = false;
    state.ext_link = true;
    state.fetch_failures = 0;
    state.muse_count = 0;
    fixture_now = 0;

    cJSON *root = cJSON_ParseWithLength(json, len);
    const cJSON *sim = cJSON_GetObjectItemCaseSensitive(root, "_sim");
    apply_sit_fixture(cJSON_GetObjectItemCaseSensitive(sim, "sit"));
    if (cJSON_IsObject(sim)) {
        const cJSON *records = cJSON_GetObjectItemCaseSensitive(sim, "player");
        if (cJSON_IsObject(records)) {
            char *library = cJSON_PrintUnformatted(records);
            if (library) {
                dash_player_parse_library(&state.player, NULL, library, strlen(library));
                cJSON_free(library);
            }
        }
        const cJSON *v;
        if ((v = cJSON_GetObjectItemCaseSensitive(sim, "now")) && cJSON_IsNumber(v)) {
            fixture_now = (int64_t)v->valuedouble;
        }
        if ((v = cJSON_GetObjectItemCaseSensitive(sim, "net")) && cJSON_IsString(v)) {
            state.net = strcmp(v->valuestring, "online") == 0       ? DASH_NET_ONLINE
                        : strcmp(v->valuestring, "connecting") == 0 ? DASH_NET_CONNECTING
                        : strcmp(v->valuestring, "down") == 0       ? DASH_NET_DOWN
                                                                    : DASH_NET_BOOTING;
        }
        if ((v = cJSON_GetObjectItemCaseSensitive(sim, "fetch_failures")) && cJSON_IsNumber(v)) {
            state.fetch_failures = v->valueint;
        }
        if ((v = cJSON_GetObjectItemCaseSensitive(sim, "mqtt_configured")) && cJSON_IsBool(v)) {
            state.mqtt_configured = cJSON_IsTrue(v);
        }
        if ((v = cJSON_GetObjectItemCaseSensitive(sim, "mqtt_connected")) && cJSON_IsBool(v)) {
            state.mqtt_connected = cJSON_IsTrue(v);
        }
        if ((v = cJSON_GetObjectItemCaseSensitive(sim, "clock_valid")) && cJSON_IsBool(v)) {
            state.clock_valid = cJSON_IsTrue(v);
        }
        if ((v = cJSON_GetObjectItemCaseSensitive(sim, "ext_link")) && cJSON_IsBool(v)) {
            state.ext_link = cJSON_IsTrue(v);
        }
        const cJSON *sensor = cJSON_GetObjectItemCaseSensitive(sim, "sensor");
        if (cJSON_IsObject(sensor)) {
            state.sensor_valid = true;
            state.temp_c = (float)cJSON_GetNumberValue(cJSON_GetObjectItem(sensor, "t"));
            state.humidity = (float)cJSON_GetNumberValue(cJSON_GetObjectItem(sensor, "h"));
        }
        apply_pomo_week(sim, fixture_now ? fixture_now : (int64_t)time(NULL));
        const cJSON *muse = cJSON_GetObjectItemCaseSensitive(sim, "muse");
        int n = cJSON_GetArraySize(muse);
        for (int i = n - 1; i >= 0; --i) { /* listed newest first; push oldest first */
            const cJSON *m = cJSON_GetArrayItem(muse, i);
            const cJSON *text = cJSON_GetObjectItem(m, "text");
            if (cJSON_IsString(text)) {
                dash_muse_push(&state, text->valuestring,
                               (int64_t)cJSON_GetNumberValue(cJSON_GetObjectItem(m, "ts")));
            }
        }
    }
    cJSON_Delete(root);
}

static bool load_fixture(const char *path)
{
    size_t len = 0;
    char *json = read_file(path, &len);
    if (!json) {
        fprintf(stderr, "cannot read %s\n", path);
        return false;
    }
    dash_state_t fresh;
    dash_state_init(&fresh);
    state = fresh;
    if (strstr(json, "\"schema\"")) {
        if (!dash_model_parse(&state, json, len)) {
            fprintf(stderr, "parse failed: %s\n", path);
        }
    }
    apply_sim_section(json, len);
    dash_flights_parse(&state.flights, json, len);
    dash_proxy_parse(&state.proxy, json, len);
    cJSON_Delete(calendar_fixture);
    cJSON *calendar_root = cJSON_ParseWithLength(json, len);
    calendar_fixture = cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(calendar_root, "calendar"), true);
    cJSON_Delete(calendar_root);
    dash_calendar_parse(&state.calendar, json, len);
    free(action_fixture);
    action_fixture = json;
    action_fixture_len = len;
    fixture_loaded_ms = wall_ms();
    printf("fixture: %s  runs=%d servers=%d events=%d muse=%d\n", path, state.run_count,
           state.server_count, state.event_count, state.muse_count);
    return true;
}

static void calendar_update_async(void *unused)
{
    calendar_update_queued = false;
    dash_ui_update(&state, calendar_shot_now ? calendar_shot_now : sim_now());
}

static void action_reply_async(void *unused)
{
    action_demo.queued = false;
    if (!action_demo.pending) return;
    action_demo.pending = false;
    dash_action_page_t page;
    bool ok = action_fixture && dash_actions_parse(&page, &action_demo.query, action_fixture, action_fixture_len);
    printf("action query run=%lld attempt=%d jobs=%d job=%lld steps=%d rows=%d total=%d\n",
           (long long)action_demo.query.run_id, action_demo.query.attempt, action_demo.query.jobs_page,
           (long long)action_demo.query.job_id, action_demo.query.steps_page, ok ? page.count : -1, ok ? page.total : -1);
    dash_ui_action_reply(action_demo.seq, ok ? &page : NULL);
}

static uint32_t action_request(const dash_action_query_t *query)
{
    uint32_t seq = ++action_demo.seq;
    action_demo.pending = query != NULL;
    if (query) {
        action_demo.query = *query;
        if (!action_demo.queued) action_demo.queued = lv_async_call(action_reply_async, NULL) == LV_RESULT_OK;
    }
    return seq;
}

static void calendar_number(cJSON *root, const char *name, double value)
{
    cJSON_DeleteItemFromObjectCaseSensitive(root, name);
    cJSON_AddNumberToObject(root, name, value);
}

static void calendar_request(int32_t day, uint16_t offset)
{
    int64_t now = calendar_shot_now ? calendar_shot_now : sim_now();
    int32_t today = dash_local_day(now);
    cJSON *reply = calendar_fixture ? cJSON_Duplicate(calendar_fixture, true) : cJSON_CreateObject();
    if (!calendar_fixture) {
        cJSON_AddNumberToObject(reply, "schema", 1);
        cJSON_AddBoolToObject(reply, "configured", false);
        cJSON_AddBoolToObject(reply, "ok", false);
        cJSON_AddNumberToObject(reply, "fetched_at", 0);
    }
    const cJSON *all = cJSON_GetObjectItemCaseSensitive(reply, "all_events");
    if (!all) all = cJSON_GetObjectItemCaseSensitive(calendar_fixture, "events");
    cJSON *events = cJSON_CreateArray(), *counts = cJSON_CreateArray();
    int total = 0;
    for (int i = 0; i < 7; ++i) {
        int n = 0;
        int64_t lo = (int64_t)(today+i)*86400-DASH_TZ_OFFSET_S;
        const cJSON *event;
        cJSON_ArrayForEach(event, all) {
            const cJSON *a = cJSON_GetObjectItemCaseSensitive(event, "start");
            const cJSON *b = cJSON_GetObjectItemCaseSensitive(event, "end");
            if (!cJSON_IsNumber(a) || !cJSON_IsNumber(b) || a->valuedouble >= lo+86400 || b->valuedouble <= lo) continue;
            ++n;
            if (today+i == day) {
                if (total >= offset && total < offset+DASH_CALENDAR_BATCH)
                    cJSON_AddItemToArray(events, cJSON_Duplicate(event, true));
                ++total;
            }
        }
        cJSON_AddItemToArray(counts, cJSON_CreateNumber(n));
    }
    cJSON_DeleteItemFromObjectCaseSensitive(reply, "events");
    cJSON_DeleteItemFromObjectCaseSensitive(reply, "all_events");
    cJSON_DeleteItemFromObjectCaseSensitive(reply, "counts");
    cJSON_AddItemToObject(reply, "events", events);
    cJSON_AddItemToObject(reply, "counts", counts);
    calendar_number(reply, "day", day);
    calendar_number(reply, "week_start", today);
    calendar_number(reply, "offset", offset);
    calendar_number(reply, "total", total);
    char *json = cJSON_PrintUnformatted(reply);
    if (json) {
        dash_calendar_parse(&state.calendar, json, strlen(json));
        cJSON_free(json);
    }
    cJSON_Delete(reply);
    printf("calendar query day=%ld offset=%u total=%d\n", (long)day, (unsigned)offset, total);
    if (!calendar_update_queued) {
        calendar_update_queued = true;
        lv_async_call(calendar_update_async, NULL);
    }
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static void scan_fixtures(const char *any_path)
{
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", any_path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
    } else {
        snprintf(dir, sizeof(dir), ".");
    }
    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) && fixture_count < SIM_FIXTURE_MAX) {
        size_t n = strlen(e->d_name);
        if (n > 5 && strcmp(e->d_name + n - 5, ".json") == 0) {
            snprintf(fixture_paths[fixture_count++], 512, "%s/%s", dir, e->d_name);
        }
    }
    closedir(d);
    qsort(fixture_paths, (size_t)fixture_count, sizeof(fixture_paths[0]), cmp_str);
    for (int i = 0; i < fixture_count; ++i) {
        if (strcmp(fixture_paths[i], any_path) == 0) {
            fixture_index = i;
        }
    }
}

static const char *const muse_samples[] = {
    "该去吃午饭了，下午两点还有课。",
    "提醒：明天上午九点交实验报告。",
    "服务器磁盘快满了，记得清理日志。",
    "今晚十点前把论文初稿发给老师。",
};

/* Mi Home control: pretend the hub answered after 700 ms. */
static char mi_req_dev[16];
static int mi_req_on, mi_req_bri;

static void mi_apply(lv_timer_t *t)
{
    for (int i = 0; i < state.mi_count; ++i) {
        dash_mi_dev_t *d = &state.mi[i];
        if (!strcmp(d->id, mi_req_dev)) {
            if (mi_req_on >= 0) {
                d->on = mi_req_on != 0;
            }
            if (mi_req_bri > 0) {
                d->bri = (int8_t)mi_req_bri;
            }
        }
    }
    dash_ui_update(&state, sim_now());
}

static void mi_request(const char *dev, int on, int bri)
{
    snprintf(mi_req_dev, sizeof(mi_req_dev), "%s", dev);
    mi_req_on = on, mi_req_bri = bri;
    lv_timer_t *t = lv_timer_create(mi_apply, 700, NULL);
    lv_timer_set_repeat_count(t, 1);
    printf("mi: %s on=%d bri=%d\n", dev, on, bri);
}

static void wifi_apply(lv_timer_t *timer)
{
    bool direct = (intptr_t)lv_timer_get_user_data(timer) != 0;
    sim_wifi.direct = direct;
    sim_wifi.extension_known = sim_wifi.upstream = sim_wifi.list_valid = !direct;
    dash_ui_set_wifi_status(&sim_wifi);
}

static int hotspot_alert; /* --hotspot-alert: 1 = new device, 2 = turned away */

/* --wifi-fault <stage>:<reason>: offline after a failed check (e.g. auth:5, no_ap:201) */
static bool sim_wifi_fault(const char *v)
{
    static const char *const stages[] = {"idle", "scan_error", "no_ap", "ap_security", "needs_setup",
                                         "clock", "auth", "dhcp", "https", "online"};
    char name[16];
    int reason = 0;
    if (sscanf(v, "%15[a-z_]:%d", name, &reason) < 1) return false;
    for (unsigned i = 0; i < sizeof(stages) / sizeof(stages[0]); ++i) {
        if (strcmp(name, stages[i])) continue;
        sim_wifi.online = sim_wifi.extension_known = sim_wifi.upstream = sim_wifi.list_valid = false;
        sim_wifi.check_valid = true;
        sim_wifi.stage = (uint8_t)i;
        sim_wifi.reason = (int16_t)reason;
        sim_wifi.check_timed_out = !reason;
        sim_wifi.retry_s = 38;
        return true;
    }
    return false;
}

/* --ext-ota <percent>|reboot|done|failed|rolled|mismatch|old: extension firmware line */
static bool sim_ext_ota(const char *v)
{
    if (!strcmp(v, "mismatch")) sim_wifi.ext_fw = DASH_EXT_FW_MISMATCH;
    else if (!strcmp(v, "old")) sim_wifi.ext_fw = DASH_EXT_FW_TOO_OLD;
    else if (!strcmp(v, "reboot")) sim_wifi.ext_ota = DASH_EXT_OTA_REBOOTING;
    else if (!strcmp(v, "done")) sim_wifi.ext_ota = DASH_EXT_OTA_SUCCEEDED;
    else if (!strcmp(v, "failed")) sim_wifi.ext_ota = DASH_EXT_OTA_FAILED;
    else if (!strcmp(v, "rolled")) sim_wifi.ext_ota = DASH_EXT_OTA_ROLLED_BACK;
    else if (v[0] >= '0' && v[0] <= '9') {
        sim_wifi.ext_ota = DASH_EXT_OTA_SENDING;
        sim_wifi.ext_ota_pct = (uint8_t)atoi(v);
    } else {
        return false;
    }
    return true;
}

static bool wifi_request(bool direct)
{
    lv_timer_t *timer = lv_timer_create(wifi_apply, 800, (void *)(intptr_t)direct);
    if (!timer) return false;
    lv_timer_set_repeat_count(timer, 1);
    return true;
}

/* Synthetic campus beacons. The associated hotspot is already excluded. */
static const dash_spec_ap_t spectrum_aps[] = {
    {1, 0, -54}, {1, 0, -60}, {1, 0, -63}, {1, 0, -66}, {1, 0, -70},
    {1, 1, -75}, {1, 0, -78}, {1, 0, -82}, {1, 0, -87}, {3, 0, -76},
    {6, 0, -45}, {6, 0, -52}, {6, 0, -55}, {6, 0, -60}, {6, 0, -63}, {6, 0, -66},
    {6, 0, -68}, {6, 0, -70}, {6, 0, -73}, {6, 0, -76}, {6, 0, -80}, {6, 1, -82}, {6, 0, -88},
    {9, 0, -77}, {11, 0, -61}, {11, 0, -68}, {11, 0, -72}, {11, 0, -76},
    {11, -1, -79}, {11, 0, -82}, {11, 0, -86}, {11, 0, -89}, {13, 0, -79}, {13, 0, -86},
};
enum { SPEC_STEP_MS = 220, SPEC_HISTORY_ROWS = 62 };
static dash_spec_acc_t spectrum_acc;
static dash_spectrum_t spectrum;
static uint32_t spectrum_rng = 0x24a0cafe;
static uint8_t spectrum_next_ch = 1;

static uint32_t spectrum_random(void)
{
    spectrum_rng ^= spectrum_rng << 13;
    spectrum_rng ^= spectrum_rng >> 17;
    spectrum_rng ^= spectrum_rng << 5;
    return spectrum_rng;
}

static void spectrum_step(void)
{
    unsigned ch = spectrum_next_ch;
    if (ch == 1) dash_spectrum_acc_reset(&spectrum_acc);
    for (unsigned i = 0; i < sizeof(spectrum_aps) / sizeof(spectrum_aps[0]); ++i) {
        dash_spec_ap_t ap = spectrum_aps[i];
        if (ap.primary != ch || spectrum_random() % 100 < 15) continue;
        ap.rssi += (int)(spectrum_random() % 9) - 4;
        dash_spectrum_acc_add(&spectrum_acc, ap);
    }
    if (ch == DASH_SPEC_CHANNELS) {
        uint32_t seq = spectrum.seq + 1;
        dash_spectrum_acc_finish(&spectrum_acc, &spectrum);
        spectrum.seq = seq;
        spectrum.sweep_ms = SPEC_STEP_MS * DASH_SPEC_CHANNELS;
    }
    spectrum.home_ch = sim_wifi.online ? 6 : 0;
    spectrum.sweep_ch = ch;
    spectrum_next_ch = ch == DASH_SPEC_CHANNELS ? 1 : ch + 1;
    dash_ui_set_spectrum(&spectrum);
}

static bool spectrum_can_scan(void)
{
    bool main_ota = state.ota.phase > DASH_OTA_IDLE && state.ota.phase < DASH_OTA_SUCCEEDED;
    bool ext_ota = sim_wifi.ext_ota > DASH_EXT_OTA_IDLE && sim_wifi.ext_ota < DASH_EXT_OTA_SUCCEEDED;
    return dash_ui_spectrum_active() && !dash_ui_screen_off() && !main_ota && !ext_ota;
}

static void spectrum_tick(lv_timer_t *timer)
{
    (void)timer;
    if (spectrum_can_scan()) {
        spectrum_step();
    } else if (spectrum.sweep_ch) {
        spectrum.sweep_ch = 0;
        spectrum_next_ch = 1;
        dash_ui_set_spectrum(&spectrum);
    }
}

/* ------------------------------------------------------------- headless shot */

static uint16_t shot_fb[DASH_UI_W * DASH_UI_H];
static uint32_t fake_ms;

static uint32_t fake_tick(void)
{
    return fake_ms;
}

static void shot_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    lv_display_flush_ready(disp);
}

/* scripted finger for --swipe tests */
static int fake_x, fake_y;
static bool fake_pressed;

static void fake_touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    data->point.x = fake_x;
    data->point.y = fake_y;
    data->state = fake_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void run_for(int ms)
{
    for (int t = 0; t < ms; t += 10) {
        fake_ms += 10;
        lv_timer_handler();
    }
}

static bool knob_sequence(const char *q)
{
    while (*q) {
        int n = 1, used = 0;
        dash_knob_ev_t ev;
        if (sscanf(q, "wait:%d%n", &n, &used) == 1 && used) {
            if ((q[used] && q[used] != ';') || n < 0 || n > 3600000) return false;
            run_for(n);
            dash_ui_update(&state, calendar_shot_now);
            q += used;
            if (*q == ';') ++q;
            continue;
        }
        if (sscanf(q, "turn:%d%n", &n, &used) == 1 && used) ev = DASH_KNOB_TURN;
        else if (sscanf(q, "hold:%d%n", &n, &used) == 1 && used) ev = DASH_KNOB_HOLD_TURN;
        else if (!strncmp(q, "click", 5)) ev = DASH_KNOB_CLICK, used = 5;
        else if (!strncmp(q, "long", 4)) ev = DASH_KNOB_LONG, used = 4;
        else if (!strncmp(q, "release", 7)) ev = DASH_KNOB_RELEASE, used = 7;
        else return false;
        if (q[used] && q[used] != ';') return false;
        dash_ui_knob(ev, n);
        q += used;
        if (*q == ';') ++q;
    }
    return true;
}

/* drag from (x0,y0) to (x1,y1) in 12 steps of 30 ms, then let the snap animation finish */
static void swipe(int x0, int y0, int x1, int y1)
{
    fake_x = x0, fake_y = y0, fake_pressed = true;
    run_for(60);
    for (int i = 1; i <= 12; ++i) {
        fake_x = x0 + (x1 - x0) * i / 12;
        fake_y = y0 + (y1 - y0) * i / 12;
        run_for(30);
    }
    fake_pressed = false;
    run_for(800);
}

static void touch_for(int x, int y, int ms)
{
    fake_x = x, fake_y = y;
    fake_pressed = true;
    run_for(ms);
    fake_pressed = false;
    run_for(120);
}

/* n quick taps at (x, y): 60 ms down, 120 ms up */
static void taps(int x, int y, int n)
{
    for (int i = 0; i < n; ++i) {
        touch_for(x, y, 60);
    }
    run_for(800);
}

static bool write_bmp(const char *path, int scale)
{
    int w = DASH_UI_W * scale, h = DASH_UI_H * scale;
    int row = (w * 3 + 3) & ~3;
    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    uint32_t size = 54u + (uint32_t)(row * h);
    uint8_t hdr[54] = {'B', 'M'};
    #define PUT32(o, v) do { hdr[o] = (uint8_t)(v); hdr[o + 1] = (uint8_t)((v) >> 8); \
        hdr[o + 2] = (uint8_t)((v) >> 16); hdr[o + 3] = (uint8_t)((v) >> 24); } while (0)
    PUT32(2, size);
    PUT32(10, 54);
    PUT32(14, 40);
    PUT32(18, (uint32_t)w);
    PUT32(22, (uint32_t)h);
    hdr[26] = 1;
    hdr[28] = 24;
    PUT32(34, (uint32_t)(row * h));
    fwrite(hdr, 1, sizeof(hdr), f);
    uint8_t *line = calloc(1, (size_t)row);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            uint16_t p = shot_fb[(y / scale) * DASH_UI_W + (x / scale)];
            uint8_t r = (uint8_t)(((p >> 11) & 0x1F) * 255 / 31);
            uint8_t g = (uint8_t)(((p >> 5) & 0x3F) * 255 / 63);
            uint8_t b = (uint8_t)((p & 0x1F) * 255 / 31);
            line[x * 3 + 0] = b;
            line[x * 3 + 1] = g;
            line[x * 3 + 2] = r;
        }
        fwrite(line, 1, (size_t)row, f);
    }
    free(line);
    fclose(f);
    return true;
}

static void apply_music(const char *text, int64_t now)
{
    int64_t ts;
    if (text && !dash_music_parse(text, strlen(text), now, &state.mac_music, &ts)) {
        fprintf(stderr, "--music: not a Now Playing payload\n");
    }
    dash_player_now_playing(&state.player, &state.mac_music, now, &state.music);
}

/* ------------------------------------------------------------ Kiki's records (pretend speaker) */

/* Made-up songs: the repository never names or holds real ones. */
static const struct { const char *title, *artist; int seconds; } demo_records[] = {
    {"晨光 (Demo)", "Kiki Band", 214},
    {"Night Ferry (Demo)", "Kiki Band", 251},
    {"一首名字很长很长的示例歌曲，用来看截断 (Demo)", "示例歌手", 305},
    {"Paper Moon (Demo)", "Kiki Band", 188},
};

static void sim_player_publish(int64_t now)
{
    state.player.updated_at = now;
    dash_player_now_playing(&state.player, &state.mac_music, now, &state.music);
}

/* The library JSON the hub would send, through the board's parser. */
static void sim_player_library(bool empty)
{
    char json[2048];
    int n = snprintf(json, sizeof(json), "{\"v\":1,\"tracks\":[");
    for (size_t i = 0; !empty && i < sizeof(demo_records) / sizeof(demo_records[0]); ++i) {
        n += snprintf(json + n, sizeof(json) - (size_t)n,
                      "%s{\"id\":\"%016zx\",\"h\":\"%016zx%048d\",\"t\":\"%s\",\"a\":\"%s\",\"d\":%d,"
                      "\"n\":2800000,\"c\":\"\"}",
                      i ? "," : "", i + 1, i + 1, 0, demo_records[i].title, demo_records[i].artist,
                      demo_records[i].seconds);
    }
    snprintf(json + n, sizeof(json) - (size_t)n, "]}");
    dash_player_parse_library(&state.player, NULL, json, strlen(json));
}

static void sim_player_hold(int index, dash_play_state_t s, uint32_t pos_ms)
{
    dash_player_t *p = &state.player;
    if (index < 0 || index >= p->count) return;
    p->current = (int8_t)index;
    snprintf(p->speaker_id, sizeof(p->speaker_id), "%s", p->tracks[index].id);
    p->state = (uint8_t)s;
    p->pos_ms = pos_ms;
    p->dur_ms = p->tracks[index].duration_s * 1000u;
    p->loaded_pct = s == DASH_PLAY_LOADING ? 37 : 100;
    p->changed_at = sim_now();
}

static void sim_player_refresh(void *arg)
{
    (void)arg;
    dash_ui_update(&state, sim_now());
}

/* What the board's app_player.c would make of a request, instantly. Like the board, the UI
 * hears about it on its next update, never inside the tap that asked. */
static void sim_player_cb(dash_player_action_t action, int track)
{
    printf("[sim] player action=%d track=%d\n", (int)action, track);
    dash_player_t *p = &state.player;
    const int shown = dash_player_shown(p);
    const dash_play_state_t s = dash_player_shown_state(p);
    const bool engaged = dash_player_engaged(p);
    if (p->link != DASH_PLAYER_READY && action != DASH_PLAYER_PAUSE && action != DASH_PLAYER_STOP) return;
    switch (action) {
    case DASH_PLAYER_PLAY:
        if (track == shown && engaged && s == DASH_PLAY_PAUSED) p->state = DASH_PLAY_PLAYING;
        else if (!(track == shown && engaged)) sim_player_hold(track, DASH_PLAY_PLAYING, 0);
        break;
    case DASH_PLAYER_TOGGLE:
        if (engaged) p->state = s == DASH_PLAY_PAUSED ? DASH_PLAY_PLAYING : DASH_PLAY_PAUSED;
        else sim_player_hold(track >= 0 ? track : shown >= 0 ? shown : 0, DASH_PLAY_PLAYING, 0);
        break;
    case DASH_PLAYER_NEXT:
    case DASH_PLAYER_PREV:
        sim_player_hold(dash_player_step(p, shown, action == DASH_PLAYER_NEXT ? 1 : -1), DASH_PLAY_PLAYING, 0);
        break;
    case DASH_PLAYER_PAUSE:
        if (engaged) p->state = DASH_PLAY_PAUSED;
        break;
    case DASH_PLAYER_STOP:
        p->state = DASH_PLAY_IDLE;
        break;
    default:
        return;
    }
    p->changed_at = sim_now();
    sim_player_publish(sim_now());
    lv_async_call(sim_player_refresh, NULL);
}

/* Interactive only: the pretend speaker moves on, and the list repeats. */
static void sim_player_tick(lv_timer_t *t)
{
    (void)t;
    dash_player_t *p = &state.player;
    if (p->state != DASH_PLAY_PLAYING || p->current < 0) return;
    p->pos_ms += 1000;
    if (p->pos_ms >= p->dur_ms) sim_player_hold(dash_player_step(p, p->current, 1), DASH_PLAY_PLAYING, 0);
    sim_player_publish(sim_now());
    dash_ui_update(&state, sim_now());
}

/* --player, after the fixture: the demo list and the speaker's state. */
static void sim_player_setup(void)
{
    const char *a = player_arg ? player_arg : "demo";
    const bool empty = !strcmp(a, "empty"), waiting = !strcmp(a, "wait"), failed = !strcmp(a, "fail");
    if (empty || waiting || failed) dash_player_init(&state.player);
    state.player.link = state.ext_link ? DASH_PLAYER_READY : DASH_PLAYER_NO_SPEAKER;
    state.player.lib_failed = failed;
    if (!waiting && !failed && !state.player.lib_ok) sim_player_library(empty);
    if (!strcmp(a, "none")) state.player.link = DASH_PLAYER_NO_SPEAKER;
    if (!strcmp(a, "old")) state.player.link = DASH_PLAYER_OLD_SPEAKER;
    const char *colon = strchr(a, ':');
    if (colon) {
        int index = atoi(colon + 1) - 1;
        dash_play_state_t s = !strncmp(a, "paused", 6) ? DASH_PLAY_PAUSED
                              : !strncmp(a, "loading", 7) ? DASH_PLAY_LOADING : DASH_PLAY_PLAYING;
        state.player.link = DASH_PLAYER_READY;
        sim_player_hold(index, s, s == DASH_PLAY_LOADING ? 0 : 63000);
    }
    sim_player_publish(sim_now());
}

/* The cover of the current song: the labelled demo, or a file the Mac script saved. */
static void apply_cover(const char *arg)
{
    if (!arg) return;
    if (!strcmp(arg, "demo")) {
        dash_ui_debug_cover(true);
        return;
    }
    FILE *f = fopen(arg, "rb");
    uint16_t *px = malloc(DASH_COVER_BYTES);
    size_t n = f && px ? fread(px, 1, DASH_COVER_BYTES, f) : 0;
    if (f) fclose(f);
    if (n != DASH_COVER_BYTES) {
        fprintf(stderr, "--cover: expected %d bytes of RGB565 in %s\n", DASH_COVER_BYTES, arg);
        free(px);
        return;
    }
    if (!state.music.cover[0]) snprintf(state.music.cover, sizeof(state.music.cover), "%s", "0000000000000000");
    dash_ui_set_cover(state.music.cover, px, free);
}

static void select_initial_view(int page, dash_tool_t tool)
{
    dash_ui_proxy_set_tab(sim_proxy_tab);
    dash_ui_set_sfx_cb(sim_sfx);
    dash_ui_set_player_cb(sim_player_cb);
    sim_player_setup();
    dash_ui_set_arcade_save_cb(sim_arcade_save);
    dash_ui_set_volume_cb(sim_volume_cb);
    dash_ui_set_brightness_cb(sim_brightness_cb);
    dash_ui_levels_restore(sim_brightness, sim_volume, sim_muted);
    sim_focus_setup();
    dash_ui_set_sit_status(&fixture_sit);
    dash_ui_set_wifi_status(&sim_wifi);
    apply_music(music_arg, fixture_now ? fixture_now : (int64_t)time(NULL));
    apply_cover(cover_arg);
    if (tool != DASH_TOOL_NONE) dash_ui_open_tool(tool);
    else dash_ui_set_page(page, false);
    if (sim_spectrum) dash_ui_open_spectrum();
    if (sign_arg) {
        const char *custom = !strncmp(sign_arg, "custom:", 7) ? sign_arg + 7 : NULL;
        int mode = custom ? DASH_SIGN_CUSTOM : name_index(sign_arg, sign_names, DASH_SIGN_COUNT);
        dash_ui_sign_set(mode < 0 ? DASH_SIGN_OFF : (dash_sign_mode_t)mode, custom);
    }
}

static void proxy_demo_event(int64_t now)
{
    dash_muse_msg_t m;
    if (sim_proxy_event && state.proxy.event_count && dash_ui_proxy_event_msg(&state.proxy.events[0], &m)) {
        dash_msg_push(&state, (dash_msg_src_t)m.src, (dash_msg_kind_t)m.kind, m.project, m.text, m.ts);
        dash_ui_update(&state, now);
        dash_ui_show_agent(&state.muse[0], 6000);
    }
}

static int run_shot(const char *out, const char *fixture, int page, dash_tool_t tool, dash_lang_t lang,
                    int64_t now_arg, const char *muse, const char *iphone, bool event, int scale, int act, bool night,
                    int react, const char *look, int run_ms, int agent, const char *swipes, bool mi_done,
                    int diary, const char *knob, bool flyover, bool sit_demo)
{
    lv_init();
    lv_tick_set_cb(fake_tick);
    lv_display_t *disp = lv_display_create(DASH_UI_W, DASH_UI_H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, shot_fb, NULL, sizeof(shot_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(disp, shot_flush);

    dash_state_init(&state);
    if (fixture && !load_fixture(fixture)) {
        return 1;
    }
    apply_ota_demo();
    if (sim_no_speaker) state.ext_link = false;
    int64_t now = now_arg ? now_arg : fixture_now ? fixture_now : (int64_t)time(NULL);
    calendar_shot_now = now;
    dash_ui_set_mi_cb(mi_request);
    dash_ui_set_calendar_cb(calendar_request);
    dash_ui_set_action_cb(action_request);
    dash_ui_set_wifi_cb(wifi_request);
    dash_ui_create(disp, lang);
    select_initial_view(page, tool);
    if (muse) {
        dash_muse_push(&state, muse, now);
    }
    if (iphone) {
        dash_msg_push(&state, DASH_SRC_IPHONE, DASH_MSG_INFO, "", iphone, now);
    }
    dash_ui_update(&state, now);
    if (sim_focus > 0) dash_ui_focus_choose((dash_focus_t)sim_focus); /* before any notice */
    proxy_demo_event(now);
    if (sim_spectrum && spectrum_can_scan()) {
        for (int i = 0; i < SPEC_HISTORY_ROWS * DASH_SPEC_CHANNELS + 7; ++i) spectrum_step();
    }
    lv_timer_create(spectrum_tick, SPEC_STEP_MS, NULL);
    if (act >= 0) {
        dash_ui_debug_activity(act);
    }
    if (night) {
        dash_ui_debug_night(1);
    }
    if (look) {
        dash_ui_debug_look(look);
    }
    if (iphone) {
        dash_ui_show_agent(&state.muse[0], 6000);
    } else if (muse) {
        dash_ui_show_muse(muse, now, 0);
    } else if (event && state.event_count) {
        dash_ui_on_event(&state.events[state.event_count - 1]);
    }
    if (react > 0) {
        dash_ui_debug_react(react);
    }
    if (agent > 0) {
        static const char *const texts[] = {"", "Kiki 重设计完成，已烧录到板子", "需要你批准运行 idf.py flash",
                                            "rate_limit: 429 Too Many Requests"};
        dash_msg_push(&state, agent == 2 ? DASH_SRC_CODEX : DASH_SRC_CLAUDE, (dash_msg_kind_t)agent, "ESPdev",
                      texts[agent], now);
        dash_ui_update(&state, now);
        dash_ui_show_agent(&state.muse[0], 0);
    }
    if (mi_done) {
        dash_event_t ev = {.id = 1, .kind = DASH_EVK_MI_DONE, .level = DASH_EVT_SUCCESS};
        snprintf(ev.subject, sizeof(ev.subject), "washer");
        dash_muse_msg_t m;
        if (dash_ui_mi_event_msg(&state, &ev, &m)) {
            dash_msg_push(&state, (dash_msg_src_t)m.src, (dash_msg_kind_t)m.kind, m.project, m.text, now);
            dash_ui_update(&state, now);
            dash_ui_show_agent(&state.muse[0], 0);
        }
    }
    if (hotspot_alert) {
        dash_muse_msg_t m;
        if (hotspot_alert == 1) dash_ui_hotspot_msg(false, "iPad", 3, now, &m);
        else dash_ui_hotspot_msg(true, "02:1A:7C:00:3E:91", 5, now, &m);
        dash_msg_push(&state, (dash_msg_src_t)m.src, (dash_msg_kind_t)m.kind, m.project, m.text, now);
        dash_ui_update(&state, now);
        dash_ui_show_agent(&state.muse[0], 0);
    }
    if (diary) {
        dash_muse_msg_t m;
        dash_ui_diary_msg(&state, now, diary == 2, &m);
        dash_msg_push(&state, (dash_msg_src_t)m.src, (dash_msg_kind_t)m.kind, m.project, m.text, now);
        dash_ui_update(&state, now);
        dash_ui_show_agent(&state.muse[0], 0);
        printf("diary (%zu bytes): %s\n", strlen(m.text), m.text);
    }
    if (sim_cc) {
        dash_ui_update(&state, now); /* the speaker line follows the fixture */
        dash_ui_cc_show(true);
        run_for(300); /* the slide in */
    }
    if (sim_clock >= 0) {
        dash_ui_clock_style_restore(sim_clock);
        dash_ui_clock_open();
    }
    if (flyover) dash_ui_debug_flyover();
    if (sit_demo) dash_ui_show_sit(true);
    if (knob) {
        if (!knob_sequence(knob)) {
            fprintf(stderr, "invalid --knob sequence\n");
            return 2;
        }
    }
    if (swipes) { /* "wait:6500;tap:x,y,n;..." also tests timed, actionable notifications */
        lv_indev_t *finger = lv_indev_create();
        lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(finger, fake_touch_read);
        lv_indev_set_display(finger, disp);
        dash_ui_attach_indev(finger);
        run_for(200);
        const char *q = swipes;
        while (*q) {
            int x0, y0, x1, y1, n, used = 0;
            int before = dash_ui_get_page();
            dash_tool_t before_tool = dash_ui_get_tool();
            int before_cc = dash_ui_cc_is_open();
            int before_clk = dash_ui_clock_is_open();
            if (sscanf(q, "wait:%d%n", &n, &used) == 1) {
                run_for(n);
                printf("wait %d ms page=%d tool=%s cc=%d clock=%d style=%d\n", n, dash_ui_get_page(),
                       tool_names[dash_ui_get_tool()], dash_ui_cc_is_open(), dash_ui_clock_is_open(),
                       dash_ui_clock_get_style());
            } else if (!strncmp(q, "muse", 4)) {
                dash_ui_show_muse("Muse priority test", now, 6000);
                used = 4;
            } else if (!strncmp(q, "lang", 4)) {
                dash_ui_set_lang(dash_ui_get_lang() == DASH_LANG_ZH ? DASH_LANG_EN : DASH_LANG_ZH);
                used = 4;
            } else if (!strncmp(q, "ota-clear", 9)) {
                state.ota = (dash_ota_status_t){0};
                dash_ui_update(&state, now);
                used = 9;
            } else if (!strncmp(q, "ota", 3)) {
                state.ota = (dash_ota_status_t){.phase = DASH_OTA_DOWNLOADING, .total = 100, .received = 42};
                dash_ui_update(&state, now);
                used = 3;
            } else if (sscanf(q, "hold:%d,%d,%d%n", &x0, &y0, &n, &used) == 3 && n > 0 && n <= 60000) {
                touch_for(x0, y0, n);
            } else if (sscanf(q, "tap:%d,%d,%d%n", &x0, &y0, &n, &used) == 3) {
                taps(x0, y0, n);
                printf("tap x%d at %d,%d  page %d -> %d  tool %s -> %s  cc %d -> %d  clock %d -> %d style=%d\n", n, x0,
                       y0, before, dash_ui_get_page(), tool_names[before_tool], tool_names[dash_ui_get_tool()],
                       before_cc, dash_ui_cc_is_open(), before_clk, dash_ui_clock_is_open(), dash_ui_clock_get_style());
            } else if (sscanf(q, "%d,%d,%d,%d%n", &x0, &y0, &x1, &y1, &used) == 4) {
                swipe(x0, y0, x1, y1);
                printf("swipe %d,%d->%d,%d  page %d -> %d  tool %s -> %s  cc %d -> %d  clock %d -> %d style=%d\n", x0,
                       y0, x1, y1, before, dash_ui_get_page(), tool_names[before_tool], tool_names[dash_ui_get_tool()],
                       before_cc, dash_ui_cc_is_open(), before_clk, dash_ui_clock_is_open(), dash_ui_clock_get_style());
            } else {
                break;
            }
            q += used;
            if (*q == ';') {
                ++q;
            }
        }
    }
    for (int t = 0; t < run_ms + 150; t += 50) { /* let animations and layout settle */
        fake_ms += 50;
        lv_timer_handler();
    }
    lv_refr_now(disp);
    if (!write_bmp(out, scale)) {
        fprintf(stderr, "cannot write %s\n", out);
        return 1;
    }
    printf("wrote %s\n", out);
    return 0;
}

/* ------------------------------------------------------------- interactive */

#if DASH_LV_SIM
static lv_obj_t *led_circle;
static lv_obj_t *led_label;

static void new_events_to_popups(void)
{
    dash_event_t fresh[DASH_MAX_EVENTS];
    int n = dash_events_take_new(&cursor, &state, fresh, DASH_MAX_EVENTS);
    const dash_event_t *last = NULL;
    for (int i = 0; i < n; ++i) {
        dash_muse_msg_t m;
        if (dash_ui_mi_event_msg(&state, &fresh[i], &m)) { /* Mi Home: into the mailbox, like an agent push */
            dash_msg_push(&state, (dash_msg_src_t)m.src, (dash_msg_kind_t)m.kind, m.project, m.text, sim_now());
            led_timers.agent_until_ms = wall_ms() + 5000;
            led_timers.agent_kind = m.kind;
            led_timers.agent_src = m.src;
            dash_ui_update(&state, sim_now());
            dash_ui_show_agent(&state.muse[0], 6000);
        } else {
            last = &fresh[i];
        }
    }
    if (last) {
        dash_ui_on_event(last);
        if (last->level == DASH_EVT_SUCCESS) {
            led_timers.success_until_ms = wall_ms() + 5000;
        }
    }
}



static void select_fixture(int i)
{
    if (i < 0 || i >= fixture_count) {
        return;
    }
    fixture_index = i;
    if (!load_fixture(fixture_paths[i])) return;
    sim_player_setup();
    dash_ui_set_sit_status(&fixture_sit);
    new_events_to_popups();
    dash_ui_update(&state, sim_now());
}

static int64_t next_event_id = 1;

static void inject_event(dash_event_kind_t kind, const char *subject)
{
    if (state.event_count >= DASH_MAX_EVENTS) {
        memmove(&state.events[0], &state.events[1], sizeof(state.events[0]) * (DASH_MAX_EVENTS - 1));
        state.event_count--;
    }
    dash_event_t *ev = &state.events[state.event_count++];
    memset(ev, 0, sizeof(*ev));
    ev->id = (int64_t)wall_ms() * 1000 + next_event_id++;
    ev->kind = kind;
    ev->level = kind == DASH_EVK_RUN_FAILED || kind == DASH_EVK_SERVER_DOWN ? DASH_EVT_ERROR
                : kind == DASH_EVK_RUN_SUCCEEDED || kind == DASH_EVK_SERVER_UP || kind == DASH_EVK_MI_DONE
                    ? DASH_EVT_SUCCESS
                                                                               : DASH_EVT_INFO;
    snprintf(ev->subject, sizeof(ev->subject), "%s", subject);
    new_events_to_popups();
    dash_ui_update(&state, sim_now());
}

static void inject_agent(dash_msg_kind_t kind)
{
    static const char *const texts[] = {"", "Kiki 重设计完成，已烧录到板子", "需要你批准运行 idf.py flash",
                                        "rate_limit: 429 Too Many Requests"};
    int64_t now = sim_now();
    dash_msg_push(&state, kind == DASH_MSG_ATTENTION ? DASH_SRC_CODEX : DASH_SRC_CLAUDE, kind, "ESPdev",
                  texts[kind], now);
    led_timers.agent_until_ms = wall_ms() + 5000;
    led_timers.agent_kind = (uint8_t)kind;
    led_timers.agent_src = state.muse[0].src;
    dash_ui_update(&state, now);
    dash_ui_show_agent(&state.muse[0], 6000);
}

static void write_diary(bool weekly)
{
    int64_t now = sim_now();
    dash_muse_msg_t m;
    dash_ui_diary_msg(&state, now, weekly, &m);
    dash_msg_push(&state, (dash_msg_src_t)m.src, (dash_msg_kind_t)m.kind, m.project, m.text, now);
    dash_ui_update(&state, now);
    dash_ui_show_agent(&state.muse[0], 12000);
    printf("diary: %s\n", m.text);
}

static int sim_activity = -1;
static int64_t sim_offset;
static int sim_night = -1;

static void key_cb(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    const char *wf = state.run_count ? state.runs[0].workflow : "ISBFweb";
    char subj[96];
    snprintf(subj, sizeof(subj), "%s #%d", wf, state.run_count ? state.runs[0].run_number + 1 : 1);
    switch (k) { /* knob + diary keys are case sensitive */
    case '[': dash_ui_knob(DASH_KNOB_TURN, -1); return;
    case ']': dash_ui_knob(DASH_KNOB_TURN, 1); return;
    case '{': dash_ui_knob(DASH_KNOB_HOLD_TURN, -1); return;
    case '}': dash_ui_knob(DASH_KNOB_HOLD_TURN, 1); return;
    case 'k': dash_ui_knob(DASH_KNOB_CLICK, 0); return;
    case 'K': dash_ui_knob(DASH_KNOB_LONG, 0); return;
    case 'y': write_diary(false); return;
    case 'Y': write_diary(true); return;
    case 'g': { /* Now Playing on/off (as the Mac script would push it) */
        static const char *const demo = "{\"v\":1,\"p\":1,\"t\":\"晴天\",\"a\":\"周杰伦\",\"s\":\"mac\",\"d\":269,\"e\":42}";
        apply_music(dash_music_active(&state.mac_music, sim_now(), NULL) ? "{\"v\":1,\"p\":0}" : demo, sim_now());
        dash_ui_update(&state, sim_now());
        return;
    }
    case 'j': /* Kiki's records: play / pause */
        sim_player_cb(DASH_PLAYER_TOGGLE, -1);
        dash_ui_update(&state, sim_now());
        return;
    case 'G': { /* labelled demo cover on/off */
        static bool demo_cover;
        demo_cover = !demo_cover;
        dash_ui_debug_cover(demo_cover);
        return;
    }
    case 'o': /* focus: off -> quiet -> sleep */
        dash_ui_focus_choose((dash_focus_t)((dash_ui_get_focus() + 1) % DASH_FOCUS_COUNT));
        return;
    case 'O': /* full-screen clock on/off */
        if (dash_ui_clock_is_open()) dash_ui_clock_close();
        else dash_ui_clock_open();
        return;
    case 'z': /* cycle the status sign */
        dash_ui_sign_set((dash_sign_mode_t)((dash_ui_get_sign() + 1) % DASH_SIGN_CUSTOM), NULL);
        return;
    default: break;
    }
    if (k == 'a' || k == 'A') {
        inject_agent(DASH_MSG_DONE);
        return;
    } else if (k == 'b' || k == 'B') {
        inject_agent(DASH_MSG_ATTENTION);
        return;
    } else if (k == 'e' || k == 'E') {
        inject_agent(DASH_MSG_ERROR);
        return;
    } else if (k == 'w' || k == 'W') {
        for (int i = 0; i < state.mi_count; ++i) {
            if (state.mi[i].kind == DASH_MI_WASHER) {
                state.mi[i].state = DASH_MI_ST_DONE;
                state.mi[i].eta = 0;
                inject_event(DASH_EVK_MI_DONE, state.mi[i].id);
                return;
            }
        }
        return;
    } else if (k == 's' || k == 'S') {
        if (state.run_count) state.runs[0].state = DASH_RUN_SUCCESS;
        inject_event(DASH_EVK_RUN_SUCCEEDED, subj);
        return;
    } else if (k == 'f' || k == 'F') {
        if (state.run_count) state.runs[0].state = DASH_RUN_FAILURE;
        inject_event(DASH_EVK_RUN_FAILED, subj);
        return;
    } else if (k == 'x' || k == 'X') {
        if (state.run_count) state.runs[0].state = DASH_RUN_RUNNING;
        inject_event(DASH_EVK_RUN_STARTED, subj);
        return;
    } else if (k == 'd' || k == 'D') {
        if (state.server_count > 1) { state.servers[1].online = false; state.servers[1].ever_reported = true; }
        inject_event(DASH_EVK_SERVER_DOWN, state.server_count > 1 ? state.servers[1].name : "server");
        return;
    } else if (k == 'u' || k == 'U') {
        if (state.server_count > 1) state.servers[1].online = true;
        inject_event(DASH_EVK_SERVER_UP, state.server_count > 1 ? state.servers[1].name : "server");
        return;
    } else if (k == 'p' || k == 'P') {
        dash_ui_pomo_toggle();
        dash_ui_update(&state, sim_now());
        return;
    } else if (k == 't' || k == 'T') {
        sim_offset += 3600;
        dash_ui_debug_time_offset(sim_offset);
        return;
    } else if (k == 'c' || k == 'C') {
        sim_activity = (sim_activity + 1) % DASH_ACT_COUNT;
        dash_ui_debug_activity(sim_activity);
        return;
    } else if (k == '0') {
        sim_activity = -1, sim_offset = 0, sim_night = -1;
        dash_ui_debug_activity(-1);
        dash_ui_debug_time_offset(0);
        dash_ui_debug_night(-1);
        return;
    } else if (k == 'n' || k == 'N') {
        sim_night = sim_night == 1 ? 0 : 1;
        dash_ui_debug_night(sim_night);
        return;
    }
    if (k == 'v' || k == 'V') {
        dash_ui_debug_flyover();
    } else if (k >= '1' && k <= '9') {
        select_fixture((int)(k - '1'));
    } else if (k == LV_KEY_LEFT) {
        if (dash_ui_clock_is_open()) dash_ui_clock_step(-1);
        else dash_ui_step_page(-1);
    } else if (k == LV_KEY_RIGHT) {
        if (dash_ui_clock_is_open()) dash_ui_clock_step(1);
        else dash_ui_step_page(1);
    } else if (k == LV_KEY_DOWN || k == LV_KEY_UP) {
        dash_ui_cc_show(k == LV_KEY_DOWN);
    } else if (k == 'm' || k == 'M') {
        static int next;
        const char *text = muse_samples[next++ % 4];
        int64_t now = sim_now();
        dash_muse_push(&state, text, now);
        dash_ui_update(&state, now);
        dash_ui_show_muse(text, now, 6000);
        led_timers.muse_until_ms = wall_ms() + 4800;
    } else if (k == 'l' || k == 'L') {
        dash_ui_set_lang(dash_ui_get_lang() == DASH_LANG_ZH ? DASH_LANG_EN : DASH_LANG_ZH);
    } else if (k == 'r' || k == 'R') {
        select_fixture(fixture_index);
    } else if (k == 'q' || k == 'Q') {
        exit(0);
    }
}

static const char *led_name(dash_led_pattern_t p)
{
    switch (p) {
    case DASH_LED_MUSE_FLASH:
        return "MUSE";
    case DASH_LED_RED:
        return "RED";
    case DASH_LED_YELLOW:
        return "YELLOW";
    case DASH_LED_GREEN_FLASH:
        return "GREEN";
    case DASH_LED_OFFLINE:
        return "OFFLINE";
    case DASH_LED_POMO_FOCUS:
        return "FOCUS";
    case DASH_LED_POMO_BREAK:
        return "BREAK";
    case DASH_LED_AGENT_DONE:
        return "AGENT OK";
    case DASH_LED_AGENT_ATTN:
        return "AGENT ?";
    case DASH_LED_AGENT_ERROR:
        return "AGENT !";
    default:
        return "OFF";
    }
}

static void tick_led(void)
{
    int64_t ms = wall_ms();
    dash_ui_get_status(&state.night, &state.pomo_phase, &state.pomo_percent);
    state.sign_mode = (uint8_t)dash_ui_get_sign();
    state.focus = (uint8_t)dash_ui_get_focus();
    dash_led_pattern_t p = dash_led_pattern(&state, &led_timers, sim_now(), ms);
    uint8_t r, g, b;
    dash_led_color_ex(p, &led_timers, ms, state.pomo_percent, &r, &g, &b);
    /* scale the dim LED values up so they are visible on a monitor */
    lv_obj_set_style_bg_color(led_circle,
                              lv_color_make((uint8_t)(r * 4 > 255 ? 255 : r * 4),
                                            (uint8_t)(g * 4 > 255 ? 255 : g * 4),
                                            (uint8_t)(b * 4 > 255 ? 255 : b * 4)),
                              0);
    lv_label_set_text(led_label, led_name(p));
}

static uint32_t sdl_tick(void)
{
    return SDL_GetTicks();
}

static int run_interactive(const char *fixture, int page, dash_tool_t tool, dash_lang_t lang, bool sit_demo)
{
    lv_init();
    lv_tick_set_cb(sdl_tick);

    lv_display_t *led_disp = lv_sdl_window_create(90, 90);
    lv_sdl_window_set_title(led_disp, "LED");
    lv_obj_t *led_scr = lv_display_get_screen_active(led_disp);
    lv_obj_set_style_bg_color(led_scr, lv_color_hex(0x0D1117), 0);
    led_circle = lv_obj_create(led_scr);
    lv_obj_remove_style_all(led_circle);
    lv_obj_set_size(led_circle, 46, 46);
    lv_obj_set_style_radius(led_circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(led_circle, LV_OPA_COVER, 0);
    lv_obj_align(led_circle, LV_ALIGN_TOP_MID, 0, 8);
    led_label = lv_label_create(led_scr);
    lv_obj_set_style_text_color(led_label, lv_color_hex(0xE6EDF3), 0);
    lv_obj_set_style_text_font(led_label, &lv_font_montserrat_12, 0);
    lv_obj_align(led_label, LV_ALIGN_BOTTOM_MID, 0, -6);

    lv_display_t *disp = lv_sdl_window_create(DASH_UI_W, DASH_UI_H);
    lv_sdl_window_set_zoom(disp, 2);
    lv_sdl_window_set_title(disp, "Kiki (s/f/x CI, d/u server, m Muse, p pomo, t/c/n time, l lang)");
    lv_display_set_default(disp);
    lv_indev_t *mouse = lv_sdl_mouse_create();
    lv_indev_set_display(mouse, disp);
    lv_indev_t *kb = lv_sdl_keyboard_create();
    lv_indev_set_display(kb, disp);

    dash_state_init(&state);
    if (fixture) {
        scan_fixtures(fixture);
        load_fixture(fixture);
        dash_events_take_new(&cursor, &state, NULL, 0); /* baseline, like the device */
    }
    dash_ui_set_mi_cb(mi_request);
    dash_ui_set_calendar_cb(calendar_request);
    dash_ui_set_action_cb(action_request);
    dash_ui_set_wifi_cb(wifi_request);
    dash_ui_create(disp, lang);
    select_initial_view(page, tool);
    dash_ui_update(&state, sim_now());
    lv_timer_create(spectrum_tick, SPEC_STEP_MS, NULL);
    lv_timer_create(sim_player_tick, 1000, NULL);
    if (sim_focus > 0) dash_ui_focus_choose((dash_focus_t)sim_focus);
    proxy_demo_event(sim_now());
    if (sim_cc) dash_ui_cc_show(true);
    if (sim_clock >= 0) {
        dash_ui_clock_style_restore(sim_clock);
        dash_ui_clock_open();
    }
    if (sit_demo) dash_ui_show_sit(true);

    /* keyboard: an invisible focused object on the top layer receives LV_EVENT_KEY */
    lv_group_t *g = lv_group_create();
    lv_obj_t *sink = lv_obj_create(lv_layer_sys());
    lv_obj_set_size(sink, 1, 1);
    lv_obj_set_clickable(sink, false);
    lv_obj_set_style_opa(sink, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(sink, key_cb, LV_EVENT_KEY, NULL);
    lv_group_add_obj(g, sink);
    lv_indev_set_group(kb, g);
    lv_group_focus_obj(sink);

    int64_t next_update = 0;
    for (;;) {
        uint32_t wait = lv_timer_handler();
        int64_t ms = wall_ms();
        if (ms >= next_update) {
            dash_ui_update(&state, sim_now());
            next_update = ms + 1000;
        }
        tick_led();
        usleep((wait > 20 ? 20 : wait) * 1000);
    }
    return 0;
}
#endif

int main(int argc, char **argv)
{
    const char *shot = NULL, *fixture = NULL, *muse = NULL, *iphone = NULL;
    int page = 0, scale = 2;
    dash_tool_t tool = DASH_TOOL_NONE;
    int64_t now = 0;
    bool event = false, night = false, flyover = false, sit_demo = false;
    int act = -1, react = 0, run_ms = 0, agent = 0;
    bool mi_done = false;
    int diary = 0;
    const char *look = NULL, *swipes = NULL, *knob = NULL;
    dash_lang_t lang = DASH_LANG_ZH;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--shot") && v) {
            shot = v, ++i;
        } else if (!strcmp(a, "--fixture") && v) {
            fixture = v, ++i;
        } else if (!strcmp(a, "--page") && v) {
            page = atoi(v), ++i;
        } else if (!strcmp(a, "--proxy-tab") && v) {
            if (strlen(v) != 1 || v[0] < '0' || v[0] > '2') {
                fprintf(stderr, "--proxy-tab expects 0, 1 or 2\n");
                return 2;
            }
            sim_proxy_tab = v[0]-'0';
            ++i;
        } else if (!strcmp(a, "--proxy-event")) {
            sim_proxy_event = true;
        } else if (!strcmp(a, "--tool") && v) {
            int selected = name_index(v, tool_names, DASH_TOOL_COUNT);
            if (selected <= DASH_TOOL_NONE) {
                fprintf(stderr, "--tool expects pomodoro, calendar, sit, health, arcade, sign, music or wifi\n");
                return 2;
            }
            tool = (dash_tool_t)selected;
            ++i;
        } else if (!strcmp(a, "--lang") && v) {
            lang = strcmp(v, "en") == 0 ? DASH_LANG_EN : DASH_LANG_ZH, ++i;
        } else if (!strcmp(a, "--now") && v) {
            now = atoll(v), ++i;
        } else if (!strcmp(a, "--muse") && v) {
            muse = v, ++i;
        } else if (!strcmp(a, "--iphone") && v) {
            iphone = v, ++i;
        } else if (!strcmp(a, "--music") && v) {
            music_arg = v, ++i;
        } else if (!strcmp(a, "--cover") && v) {
            cover_arg = v, ++i;
        } else if (!strcmp(a, "--player") && v) {
            player_arg = v, ++i;
        } else if (!strcmp(a, "--sign") && v) {
            sign_arg = v, ++i;
        } else if (!strcmp(a, "--scale") && v) {
            scale = atoi(v) < 1 ? 1 : atoi(v), ++i;
        } else if (!strcmp(a, "--event")) {
            event = true;
        } else if (!strcmp(a, "--night")) {
            night = true;
        } else if (!strcmp(a, "--flyover")) {
            flyover = true;
        } else if (!strcmp(a, "--sit-demo")) {
            sit_demo = true;
        } else if (!strcmp(a, "--spectrum")) {
            sim_spectrum = true;
        } else if (!strcmp(a, "--cc")) {
            sim_cc = true;
        } else if (!strcmp(a, "--muted")) {
            sim_muted = true;
        } else if (!strcmp(a, "--no-speaker")) {
            sim_no_speaker = true;
        } else if (!strcmp(a, "--focus") && v) {
            sim_focus = name_index(v, focus_names, DASH_FOCUS_COUNT);
            if (sim_focus < 0) {
                fprintf(stderr, "--focus expects off, quiet or sleep\n");
                return 2;
            }
            ++i;
        } else if (!strcmp(a, "--sleep-window") && v) {
            if (!parse_window(v)) {
                fprintf(stderr, "--sleep-window expects HH:MM-HH:MM\n");
                return 2;
            }
            ++i;
        } else if (!strcmp(a, "--clock") && v) {
            sim_clock = atoi(v);
            if (sim_clock < 0 || sim_clock >= DASH_CLOCK_STYLES) {
                fprintf(stderr, "--clock expects 0..%d\n", DASH_CLOCK_STYLES - 1);
                return 2;
            }
            ++i;
        } else if (!strcmp(a, "--volume") && v) {
            sim_volume = atoi(v), ++i;
        } else if (!strcmp(a, "--brightness") && v) {
            sim_brightness = atoi(v), ++i;
        } else if (!strcmp(a, "--act") && v) {
            act = atoi(v), ++i;
        } else if (!strcmp(a, "--react") && v) {
            react = atoi(v), ++i;
        } else if (!strcmp(a, "--look") && v) {
            look = v, ++i;
        } else if (!strcmp(a, "--agent") && v) {
            agent = !strcmp(v, "done") ? 1 : !strcmp(v, "attention") ? 2 : !strcmp(v, "error") ? 3 : 0, ++i;
        } else if (!strcmp(a, "--mi-done")) {
            mi_done = true;
        } else if (!strcmp(a, "--diary") && v) {
            diary = !strcmp(v, "week") ? 2 : 1, ++i;
        } else if (!strcmp(a, "--knob") && v) {
            knob = v, ++i;
        } else if (!strcmp(a, "--swipe") && v) {
            swipes = v, ++i;
        } else if (!strcmp(a, "--ms") && v) {
            run_ms = atoi(v), ++i;
        } else if (!strcmp(a, "--ota") && v) {
            ota_demo = v, ++i;
        } else if (!strcmp(a, "--hotspot-alert") && v) {
            hotspot_alert = !strcmp(v, "new") ? 1 : !strcmp(v, "away") ? 2 : 0, ++i;
        } else if (!strcmp(a, "--wifi-fault") && v) {
            if (!sim_wifi_fault(v)) {
                fprintf(stderr, "--wifi-fault expects <stage>:<reason>, e.g. auth:5\n");
                return 2;
            }
            ++i;
        } else if (!strcmp(a, "--ext-ota") && v) {
            if (!sim_ext_ota(v)) {
                fprintf(stderr, "--ext-ota expects a percent, reboot, done, failed, rolled, mismatch or old\n");
                return 2;
            }
            ++i;
        } else if (a[0] != '-') {
            fixture = a;
        } else {
            fprintf(stderr, "unknown option %s\n", a);
            return 2;
        }
    }
    if (sim_spectrum) tool = DASH_TOOL_WIFI;
    /* Keep the former health tool-page number usable at the CLI boundary. */
    if (tool == DASH_TOOL_NONE && page == 8) tool = DASH_TOOL_HEALTH;
    if (shot) {
        return run_shot(shot, fixture, page, tool, lang, now, muse, iphone, event, scale, act, night, react, look, run_ms, agent, swipes, mi_done,
                        diary, knob, flyover, sit_demo);
    }
#if DASH_LV_SIM
    return run_interactive(fixture, page, tool, lang, sit_demo);
#else
    fprintf(stderr, "built without SDL\n");
    return 2;
#endif
}
