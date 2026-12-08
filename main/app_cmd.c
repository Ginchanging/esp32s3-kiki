/*
 * Extra "@sysu" serial commands (campus.py adds matching subcommands).
 * Secrets arrive hex-encoded so any byte survives the line protocol.
 *
 *   TOKEN <hex>|clear     device token for the hub  (NVS dash/token)
 *   BEMFA <hex>|clear     Bemfa UID for Muse alerts (NVS muse/uid)
 *   MUSE <hex>            inject a local Muse alert (UTF-8 text)
 *   AGENT <hex>           inject an agent-bemfa-notify JSON payload
 *   LANG zh|en            UI language               (NVS dash/lang)
 *   DEMO ok|gh_failed|gh_running|server_down|off
 *   LED <gpio>|off        onboard WS2812 pin        (NVS dash/led_gpio)
 *   DASH                  print dashboard status
 *   MIRROR on|off|full    stream rendered frames to scripts/mirror.py
 *   TOUCH <x> <y> <0|1>   touch from the mirror window
 *   CAT act <0..10> | react <1..9> | look <name> | night on|off | time <+hours> | pomo | auto
 *   MI <dev> on|off|bri <1..100>   Mi Home control through the hub (e.g. MI lamp on)
 *   KNOB cw|ccw [n] | hold cw|ccw [n] | press | long | release | rev
 *                         act like the EC11 knob (rev flips its direction, NVS dash/knob_rev)
 *   LCD [inv|rgb|mx|my|tmx|tmy|txy | bl <0..100> | mhz <5..80> | reset]
 *                         screen status, or toggle a per-module fix / set backlight or SPI clock
 *                         (NVS dash/lcd_flags, lcd_bl, lcd_mhz; applied live by the UI task)
 *   WIFIPS on|off         Wi-Fi modem-sleep (NVS dash/wifi_ps; off = steadier 3V3 for the screen)
 *   SPECTRUM [on|off]     latest channel survey (on starts a 60 s diagnostic scan)
 *   SIT [status|on|off|range <cm>|demo]   desk-presence radar and reminder
 *   MUSIC <hex>|off       inject a Now Playing payload (JSON or "title - artist", UTF-8)
 *   COVER demo|off        labelled demo cover for the song shown (checks colours on the panel)
 *   PLAY [<1..8>|toggle|pause|resume|next|prev|stop|lib]   Kiki's records on the extension's speaker
 *   SIGN off|dnd|onair|brb|sleep | custom <hex>   full-screen status sign (custom text: NVS dash/sign_text)
 *   WHEEL <hex>|reset     custom decision-wheel options, comma-separated UTF-8 (NVS dash/wheel)
 *   VOL <0..100>|mute|unmute   speaker volume on the extension, as in the control center
 *                         (NVS dash/sfx_vol, dash/sfx_mute; a short tick plays the new level)
 *   CC open|close         the control center (brightness, volume), e.g. for mirror screenshots
 *   FOCUS off|quiet|sleep focus: quiet = no popups or flashes; sleep = screen off too (NVS dash/focus)
 *   SLEEP HH:MM-HH:MM|off the daily automatic sleep window (default 02:00-06:00)
 *   CLKFACE on|off|next|prev|<0..6> full-screen clock mode (NVS dash/clock_style; CLOCK <epoch> sets RTC)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "campus_net.h"
#include "dash_sit.h"
#include "dash_ui.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#define P CAMPUS_USB_PREFIX

static int hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* Hex -> bytes; rejects control characters. Returns length or -1. */
static int unhex(const char *in, char *out, size_t cap)
{
    size_t n = strlen(in);
    if (n == 0 || n % 2 || n / 2 >= cap) {
        return -1;
    }
    for (size_t i = 0; i < n; i += 2) {
        int hi = hexval(in[i]), lo = hexval(in[i + 1]);
        if (hi < 0 || lo < 0) {
            return -1;
        }
        unsigned char b = (unsigned char)(hi * 16 + lo);
        if (b < 0x20 || b == 0x7F) {
            return -1;
        }
        out[i / 2] = (char)b;
    }
    out[n / 2] = '\0';
    return (int)(n / 2);
}

static void wipe(void *p, size_t n)
{
    volatile unsigned char *b = p;
    while (n--) {
        *b++ = 0;
    }
}

static bool cmd_secret(const char *arg, const char *ns, const char *key, const char *label,
                       size_t min_len)
{
    esp_err_t err;
    if (!strcmp(arg, "clear")) {
        err = app_nvs_erase(ns, key);
        printf(P "%s cleared=%d\n", label, err == ESP_OK);
        return err == ESP_OK;
    }
    char value[128];
    int len = unhex(arg, value, sizeof(value));
    if (len < (int)min_len) {
        printf(P "%s error=invalid_input\n", label);
        wipe(value, sizeof(value));
        return false;
    }
    err = app_nvs_set_str(ns, key, value);
    wipe(value, sizeof(value));
    printf(P "%s saved=%d err=%s\n", label, err == ESP_OK, esp_err_to_name(err));
    return err == ESP_OK;
}

static const char *fresh_name(dash_freshness_t f)
{
    switch (f) {
    case DASH_FRESH_OK:
        return "live";
    case DASH_FRESH_STALE:
        return "stale";
    case DASH_FRESH_OFFLINE:
        return "offline";
    default:
        return "none";
    }
}

static void sit_command(const char *args)
{
    if (!*args || !strcmp(args, "status")) {
        app_sit_print_status(P);
        return;
    }
    if (!strcmp(args, "demo")) {
        app_sit_request_demo();
        printf(P "sit demo=queued\n");
        return;
    }

    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (!strcmp(args, "on") || !strcmp(args, "off")) {
        err = app_sit_set_enabled(!strcmp(args, "on"));
    } else if (!strncmp(args, "range ", 6) && args[6] >= '0' && args[6] <= '9') {
        char *end;
        unsigned long cm = strtoul(args + 6, &end, 10);
        if (!*end && cm > 0 && cm <= DASH_LD2402_MAX_CM) err = app_sit_set_range((unsigned)cm);
    }
    if (err == ESP_OK) app_sit_print_status(P);
    else printf(P "sit error=%s\n", esp_err_to_name(err));
}

bool app_cmd_handle(char *line)
{
    if (!strncmp(line, "EXT ", 4)) return app_ext_command(line);
    if (!strncmp(line, "TOKEN ", 6)) {
        if (cmd_secret(line + 6, "dash", "token", "token", 16)) {
            app_notify_token_changed();
        }
        wipe(line, strlen(line));
        return true;
    }
    if (!strncmp(line, "BEMFA ", 6)) {
        if (cmd_secret(line + 6, "muse", "uid", "bemfa", 8)) {
            app_notify_bemfa_changed();
        }
        wipe(line, strlen(line));
        return true;
    }
    if (!strncmp(line, "MUSE ", 5)) {
        char text[DASH_MUSE_TEXT];
        if (unhex(line + 5, text, sizeof(text)) <= 0) {
            printf(P "muse error=invalid_input\n");
        } else {
            app_text_alert_arrived(DASH_SRC_MUSE, text, time(NULL));
            printf(P "muse injected=1\n");
        }
        return true;
    }
    if (!strncmp(line, "AGENT ", 6)) {
        char json[DASH_MUSE_TEXT + 40];
        static dash_muse_msg_t m;
        int n = unhex(line + 6, json, sizeof(json));
        if (n <= 0 || !dash_agent_parse(json, (size_t)n, &m)) {
            printf(P "agent error=invalid_input\n");
        } else {
            app_agent_arrived(&m, time(NULL));
            printf(P "agent injected=1\n");
        }
        return true;
    }
    if (!strncmp(line, "LANG ", 5)) {
        const char *v = line + 5;
        if (strcmp(v, "zh") && strcmp(v, "en")) {
            printf(P "lang error=invalid_input\n");
            return true;
        }
        dash_lang_t lang = !strcmp(v, "en") ? DASH_LANG_EN : DASH_LANG_ZH;
        app_request_lang(lang); /* the UI task applies and saves it */
        printf(P "lang set=%s\n", v);
        return true;
    }
    if (!strncmp(line, "DEMO ", 5)) {
        const char *v = line + 5;
        if (!strcmp(v, "off")) {
            app_demo_off();
            printf(P "demo active=0\n");
        } else if (app_demo_load(v)) {
            printf(P "demo active=1 fixture=%s\n", v);
        } else {
            printf(P "demo error=unknown_fixture\n");
        }
        return true;
    }
    if (!strncmp(line, "LED ", 4)) {
        const char *v = line + 4;
        uint32_t gpio = !strcmp(v, "off") ? 0 : (uint32_t)atoi(v);
        if (strcmp(v, "off") && (gpio == 0 || gpio > 48)) {
            printf(P "led error=invalid_input\n");
            return true;
        }
        esp_err_t err = app_nvs_set_u32("dash", "led_gpio", gpio);
        app_notify_led_changed();
        printf(P "led gpio=%u saved=%d\n", (unsigned)gpio, err == ESP_OK);
        return true;
    }
    if (!strncmp(line, "MUSIC ", 6)) {
        char text[DASH_MUSE_TEXT];
        int n = !strcmp(line + 6, "off") ? snprintf(text, sizeof(text), "off") : unhex(line + 6, text, sizeof(text));
        bool ok = n > 0 && app_music_arrived(text, (size_t)n, time(NULL), false);
        printf(P "music %s\n", ok ? "injected=1" : "error=invalid_input");
        return true;
    }
    if (!strcmp(line, "PLAY") || !strncmp(line, "PLAY ", 5)) {
        const char *arg = line[4] ? line + 5 : "";
        static const struct { const char *name; dash_player_action_t action; } words[] = {
            {"toggle", DASH_PLAYER_TOGGLE}, {"pause", DASH_PLAYER_PAUSE}, {"resume", DASH_PLAYER_RESUME},
            {"next", DASH_PLAYER_NEXT}, {"prev", DASH_PLAYER_PREV}, {"stop", DASH_PLAYER_STOP},
            {"lib", DASH_PLAYER_REFRESH},
        };
        dash_player_action_t action = 0;
        int track = -1;
        for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
            if (!strcmp(arg, words[i].name)) action = words[i].action;
        }
        if (!action && arg[0] >= '1' && arg[0] < '1' + DASH_PLAYER_TRACKS && !arg[1]) {
            action = DASH_PLAYER_PLAY;
            track = arg[0] - '1';
        }
        if (action) app_player_request(action, track);
        if (arg[0] && !action) {
            printf(P "player error=invalid_input\n");
            return true;
        }
        app_player_print_status(P);
        dash_state_t *st = app_lock(); /* titles stay off the serial log; ids identify the songs */
        for (int i = 0; i < st->player.count; ++i) {
            printf(P "player track=%d id=%s duration_s=%u cover=%d\n", i + 1, st->player.tracks[i].id,
                   st->player.tracks[i].duration_s, st->player.tracks[i].cover[0] != 0);
        }
        app_unlock(false);
        return true;
    }
    if (!strcmp(line, "COVER demo") || !strcmp(line, "COVER off")) {
        app_ui_request(line);
        printf(P "cover %s\n", line + 6);
        return true;
    }
    if (!strncmp(line, "SIGN ", 5)) {
        static const char *const modes[] = {"off", "dnd", "onair", "brb", "sleep"};
        const char *v = line + 5;
        if (!strncmp(v, "custom ", 7)) {
            char text[DASH_SIGN_TEXT];
            if (unhex(v + 7, text, sizeof(text)) <= 0) {
                printf(P "sign error=invalid_input\n");
                return true;
            }
            esp_err_t err = app_nvs_set_str("dash", "sign_text", text);
            char req[sizeof(text) + 16];
            snprintf(req, sizeof(req), "SIGN custom %s", text);
            app_ui_request(req);
            printf(P "sign mode=custom saved=%d\n", err == ESP_OK);
            return true;
        }
        for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
            if (!strcmp(v, modes[i])) {
                app_ui_request(line);
                printf(P "sign mode=%s\n", v);
                return true;
            }
        }
        printf(P "sign error=invalid_input\n");
        return true;
    }
    if (!strncmp(line, "VOL ", 4)) {
        const char *v = line + 4;
        char *end = NULL;
        long n = strtol(v, &end, 10);
        bool number = end != v && !*end && n >= 0 && n <= 100;
        if (!number && strcmp(v, "mute") && strcmp(v, "unmute")) {
            printf(P "vol error=invalid_input\n");
            return true;
        }
        app_ui_request(line); /* the UI task owns the level and saves it */
        printf(P "vol request=%s\n", v);
        return true;
    }
    if (!strncmp(line, "FOCUS ", 6)) {
        const char *v = line + 6;
        if (strcmp(v, "off") && strcmp(v, "quiet") && strcmp(v, "sleep")) {
            printf(P "focus error=invalid_input\n");
            return true;
        }
        app_ui_request(line);
        printf(P "focus request=%s\n", v);
        return true;
    }
    if (!strncmp(line, "SLEEP ", 6)) {
        int h0, m0, h1, m1;
        bool off = !strcmp(line + 6, "off");
        if (!off && (sscanf(line + 6, "%d:%d-%d:%d", &h0, &m0, &h1, &m1) != 4 || h0 < 0 || h0 > 23 || h1 < 0 ||
                     h1 > 23 || m0 < 0 || m0 > 59 || m1 < 0 || m1 > 59)) {
            printf(P "sleep error=invalid_input\n");
            return true;
        }
        app_ui_request(line);
        printf(P "sleep window=%s\n", line + 6);
        return true;
    }
    if (!strcmp(line, "CC open") || !strcmp(line, "CC close")) {
        app_ui_request(line);
        printf(P "cc %s\n", line + 3);
        return true;
    }
    if (!strncmp(line, "CLKFACE ", 8)) {
        const char *v = line + 8;
        bool style_num = v[0] >= '0' && v[0] < '0' + DASH_CLOCK_STYLES && !v[1];
        if (!style_num && strcmp(v, "on") && strcmp(v, "off") && strcmp(v, "next") && strcmp(v, "prev")) {
            printf(P "clkface error=invalid_input\n");
            return true;
        }
        app_ui_request(line);
        printf(P "clkface request=%s\n", v);
        return true;
    }
    if (!strncmp(line, "WHEEL ", 6)) {
        char csv[DASH_WHEEL_TEXT] = "";
        bool reset = !strcmp(line + 6, "reset");
        if (!reset && unhex(line + 6, csv, sizeof(csv)) <= 0) {
            printf(P "wheel error=invalid_input\n");
            return true;
        }
        esp_err_t err = reset ? app_nvs_erase("dash", "wheel") : app_nvs_set_str("dash", "wheel", csv);
        char req[sizeof(csv) + 8];
        snprintf(req, sizeof(req), "WHEEL %s", csv);
        app_ui_request(req);
        printf(P "wheel %s saved=%d\n", reset ? "reset=1" : "set=1", err == ESP_OK);
        return true;
    }
    if (!strncmp(line, "CAT ", 4)) {
        app_cat_request(line + 4);
        printf(P "cat request=%s\n", line + 4);
        return true;
    }
    if (!strncmp(line, "MI ", 3)) {
        char dev[16], op[8];
        int bri = -1;
        int got = sscanf(line + 3, "%15s %7s %d", dev, op, &bri);
        int on = got >= 2 && !strcmp(op, "on") ? 1 : got >= 2 && !strcmp(op, "off") ? 0 : -1;
        bool is_bri = got == 3 && !strcmp(op, "bri") && bri >= 1 && bri <= 100;
        if (on < 0 && !is_bri) {
            printf(P "mi error=invalid_input\n");
            return true;
        }
        app_request_mi(dev, on, is_bri ? bri : -1);
        printf(P "mi request=%s %s\n", dev, is_bri ? "bri" : op);
        return true;
    }
    if (!strncmp(line, "KNOB ", 5)) {
        char a[8] = "", b[8] = "";
        int n = 1;
        int got = sscanf(line + 5, "%7s %7s %d", a, b, &n);
        bool hold = !strcmp(a, "hold");
        const char *dir = hold ? b : a;
        if (!hold && got >= 2) {
            n = atoi(b); /* "cw 3" */
        }
        n = n < 1 ? 1 : n > 20 ? 20 : n;
        if (!strcmp(dir, "cw") || !strcmp(dir, "ccw")) {
            app_knob_push(hold ? DASH_KNOB_HOLD_TURN : DASH_KNOB_TURN, !strcmp(dir, "cw") ? n : -n);
        } else if (!strcmp(a, "press")) {
            app_knob_push(DASH_KNOB_CLICK, 0);
        } else if (!strcmp(a, "long")) {
            app_knob_push(DASH_KNOB_LONG, 0);
        } else if (!strcmp(a, "release")) {
            app_knob_push(DASH_KNOB_RELEASE, 0);
        } else if (!strcmp(a, "rev")) {
            uint32_t rev = 0;
            app_nvs_get_u32("dash", "knob_rev", &rev);
            rev = !rev;
            esp_err_t err = app_nvs_set_u32("dash", "knob_rev", rev);
            app_knob_set_reverse(rev != 0);
            printf(P "knob reversed=%u saved=%d\n", (unsigned)rev, err == ESP_OK);
            return true;
        } else {
            printf(P "knob error=invalid_input\n");
            return true;
        }
        printf(P "knob event=%s\n", line + 5);
        return true;
    }
    if (!strcmp(line, "LCD") || !strncmp(line, "LCD ", 4)) {
        const char *v = line[3] ? line + 4 : "";
        static const struct {
            const char *name;
            uint32_t bit;
        } opts[] = {LCD_FLAG_NAMES};
        uint32_t flags = 0;
        int n = 0;
        esp_err_t err = ESP_OK;
        app_nvs_get_u32("dash", "lcd_flags", &flags);
        bool done = !*v;
        for (size_t i = 0; !done && i < sizeof(opts) / sizeof(opts[0]); ++i) {
            if (!strcmp(v, opts[i].name)) {
                err = app_nvs_set_u32("dash", "lcd_flags", flags ^ opts[i].bit);
                printf(P "lcd %s=%d saved=%d\n", v, !(flags & opts[i].bit), err == ESP_OK);
                done = true;
            }
        }
        if (done) {
            /* status or a flag toggled */
        } else if (sscanf(v, "bl %d", &n) == 1 && n >= 0 && n <= 100) {
            err = app_nvs_set_u32("dash", "lcd_bl", (uint32_t)n);
            printf(P "lcd bl=%d saved=%d\n", n, err == ESP_OK);
        } else if (sscanf(v, "mhz %d", &n) == 1 && n >= LCD_MIN_MHZ && n <= LCD_MAX_MHZ) {
            err = app_nvs_set_u32("dash", "lcd_mhz", (uint32_t)n);
            printf(P "lcd mhz=%d saved=%d\n", n, err == ESP_OK);
        } else if (!strcmp(v, "reset")) {
            app_nvs_erase("dash", "lcd_flags");
            app_nvs_erase("dash", "lcd_bl");
            app_nvs_erase("dash", "lcd_mhz");
            printf(P "lcd reset=1\n");
        } else {
            printf(P "lcd error=invalid_input\n");
            return true;
        }
        if (*v) {
            app_lcd_request_reload(); /* also re-probes the touch chip */
        } else {
            app_lcd_print_status(P);
        }
        return true;
    }
    if (!strncmp(line, "WIFIPS ", 7)) {
        const char *v = line + 7;
        if (strcmp(v, "on") && strcmp(v, "off")) {
            printf(P "wifips error=invalid_input\n");
            return true;
        }
        esp_err_t err = app_nvs_set_u32("dash", "wifi_ps", !strcmp(v, "on"));
        app_wifi_ps_apply();
        printf(P "wifips on=%d saved=%d\n", app_wifi_ps_on(), err == ESP_OK);
        return true;
    }
    if (!strncmp(line, "TOUCH ", 6)) {
        int x, y, p;
        if (sscanf(line + 6, "%d %d %d", &x, &y, &p) == 3) {
            app_touch_set(x, y, p != 0);
        }
        return true;
    }
    if (!strncmp(line, "MIRROR ", 7)) {
        const char *v = line + 7;
        bool on = !strcmp(v, "on") || !strcmp(v, "full");
        if (!on && strcmp(v, "off")) {
            printf(P "mirror error=invalid_input\n");
            return true;
        }
        app_mirror_request(on);
        printf(P "mirror active=%d\n", on);
        return true;
    }
    if (!strcmp(line, "SIT") || !strncmp(line, "SIT ", 4)) {
        sit_command(line[3] ? line + 4 : "");
        return true;
    }
    if (!strcmp(line, "SPECTRUM") || !strncmp(line, "SPECTRUM ", 9)) {
        const char *mode = line[8] ? line + 9 : "";
        if (!strcmp(mode, "on") || !strcmp(mode, "off")) {
            app_spectrum_force(!strcmp(mode, "on"));
        } else if (*mode) {
            printf(P "spectrum error=invalid_input\n");
            return true;
        }
        app_spectrum_print_status(P);
        return true;
    }
    if (!strcmp(line, "DASH")) {
        app_ota_print_status(P);
        app_boot_print_status(P);
        app_perf_print_status(P);
        app_lv_mem_print_status(P);
        char tmp[80];
        bool token = app_nvs_get_str("dash", "token", tmp, sizeof(tmp)) == ESP_OK && tmp[0];
        bool uid = app_nvs_get_str("muse", "uid", tmp, sizeof(tmp)) == ESP_OK && tmp[0];
        wipe(tmp, sizeof(tmp));
        uint32_t led = LED_DEFAULT_GPIO;
        app_nvs_get_u32("dash", "led_gpio", &led);
        dash_state_t *st = app_lock();
        int64_t now = time(NULL);
        printf(P "dash token=%d bemfa=%d mqtt=%d demo=%d fresh=%s failures=%d "
                 "last_ok_ago=%lld runs=%d servers=%d muse=%d mi=%d mi_ok=%d led=%u heap=%u min_heap=%u "
                 "psram=%u uptime=%lld\n",
               token, uid, st->mqtt_connected, app_demo_active(),
               fresh_name(dash_freshness(st, now)), st->fetch_failures,
               app_fetch_ok_age_ms() < 0 ? -1LL : (long long)(app_fetch_ok_age_ms() / 1000),
               st->run_count,
               st->server_count, st->muse_count, st->have_mi ? st->mi_count : -1, st->mi_ok,
               (unsigned)led,
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
               (long long)(esp_timer_get_time() / 1000000));
        int focus_mode, sleep_from, sleep_to;
        bool screen_off;
        app_unlock(false); /* app_focus_status takes the lock itself */
        app_focus_status(&focus_mode, &sleep_from, &sleep_to, &screen_off);
        printf(P "focus mode=%d from=%d to=%d screen_off=%d\n", focus_mode, sleep_from, sleep_to, screen_off);
        st = app_lock();
        printf(P "flights configured=%d ok=%d status=%d count=%d failures=%d age=%lld\n",
               st->flights.configured, st->flights.ok, (int)dash_flights_status(&st->flights, now),
               st->flights.count, st->flights.fetch_failures,
               st->flights.fetched_at ? (long long)(now-st->flights.fetched_at) : -1LL);
        printf(P "calendar configured=%d ok=%d fresh=%d day=%ld count=%u total=%u offset=%u failures=%u age=%lld\n",
               st->calendar.configured, st->calendar.ok, dash_calendar_fresh(&st->calendar, now),
               (long)st->calendar.day, (unsigned)st->calendar.count, (unsigned)st->calendar.total,
               (unsigned)st->calendar.offset, st->calendar.fetch_failures,
               st->calendar.fetched_at ? (long long)(now-st->calendar.fetched_at) : -1LL);
        printf(P "health configured=%d ok=%d error=%d age=%lld model_bytes=%u\n",
               st->health.configured, st->health.ok, st->health.error,
               st->health.fetched_at ? (long long)(now-st->health.fetched_at) : -1LL,
               (unsigned)sizeof(st->health));
        app_unlock(false);
        app_sensor_print_status(P);
        app_sit_print_status(P);
        app_led_print_status(P);
        app_player_print_status(P);
        return true;
    }
    return false;
}
