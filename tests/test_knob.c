/* Exercise real shared LVGL interactions with a controllable monotonic clock. */
#include "dash_ui.h"
#include "dash_cat.h"
#include "dash_cc_ui.h"
#include "dash_clock_ui.h"
#include "dash_i18n.h"
#include "dash_flight_ui.h"
#include "dash_proxy_ui.h"
#include "knob_button.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static uint32_t ticks = 10000;
static uint16_t pixels[240 * 320];
static dash_state_t state;
static const int64_t utc = 1794844800;
static int duration_saves, saved_duration, saved_count, saved_minutes;
static int mi_requests, mi_on, mi_bri;
static int wifi_requests;
static bool wifi_direct;
static lv_point_t touch_point;
static bool touch_down;
static dash_action_query_t action_query;
static uint32_t action_seq;
static unsigned sound_count[DASH_SFX_COUNT];
static uint32_t clock_ms(void) { return ticks; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{ (void)a; (void)px; lv_display_flush_ready(d); }
static void run(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) { ticks += 20; lv_timer_handler(); }
    lv_refr_now(NULL);
}

static void click(void)
{
    dash_ui_knob(DASH_KNOB_CLICK, 0);
    run(360);
}

static void triple_click(void)
{
    int page = dash_ui_get_page();
    dash_tool_t tool = dash_ui_get_tool();
    for (int i = 0; i < 2; ++i) {
        dash_ui_knob(DASH_KNOB_CLICK, 0);
        run(120);
        assert(dash_ui_get_page() == page && dash_ui_get_tool() == tool);
    }
    dash_ui_knob(DASH_KNOB_CLICK, 0);
    assert(dash_ui_get_page() == DASH_PAGE_ROOM && dash_ui_get_tool() == DASH_TOOL_NONE);
}

static void update(void) { dash_ui_update(&state, utc); }
static void duration_saved(int m) { ++duration_saves; saved_duration = m; }
static void totals_saved(int n, int m, int day)
{ (void)day; saved_count = n; saved_minutes = m; }
static void mi_request(const char *dev, int on, int bri)
{ assert(!strcmp(dev, state.mi[0].id)); ++mi_requests; mi_on = on; mi_bri = bri; }
static uint32_t action_request(const dash_action_query_t *query)
{
    action_query = query ? *query : (dash_action_query_t){0};
    return ++action_seq;
}
static lv_obj_t *find_label(lv_obj_t *o, const char *text)
{
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        lv_obj_t *found = find_label(lv_obj_get_child(o, i), text);
        if (found) return found;
    }
    return NULL;
}
static bool text(const char *s) { return find_label(lv_screen_active(), s) != NULL; }
/* Like text(), but the label and all its parents must be unhidden. */
static bool shown(const char *s)
{
    lv_obj_t *o = find_label(lv_screen_active(), s);
    for (lv_obj_t *p = o; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_is_hidden(p)) return false;
    }
    return o != NULL;
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point = touch_point;
    data->state = touch_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void tap(int x, int y)
{
    touch_point = (lv_point_t){x, y};
    touch_down = true;
    run(60);
    touch_down = false;
    run(60);
}

static bool wifi_request(bool direct)
{
    ++wifi_requests;
    wifi_direct = direct;
    return true;
}

static void test_wifi_tool(lv_display_t *display)
{
    lv_indev_t *finger = lv_indev_create();
    lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(finger, display);
    lv_indev_set_read_cb(finger, touch_read);
    dash_ui_attach_indev(finger);
    dash_ui_set_wifi_cb(wifi_request);
    dash_wifi_status_t status = {.paired = true, .online = true, .have_profile = true};
    dash_ui_set_wifi_status(&status);
    tap(177, 264); /* the last card of the 2x4 menu */
    assert(dash_ui_get_tool() == DASH_TOOL_WIFI);
    assert(text("Hotspot list unavailable"));
    tap(120, 271);
    assert(wifi_requests == 0);

    status.extension_known = status.list_valid = status.upstream = true;
    status.count = 2;
    status.clients[0].is_main = true;
    status.clients[1] = (dash_wifi_client_t){.name = "iPhone", .mac = {2, 0, 0, 0, 0, 1}};
    dash_ui_set_wifi_status(&status);
    assert(text("Hotspot devices: 2/5") && text("Kiki main board") && text("iPhone"));
    status.count = 5;
    status.clients[2] = (dash_wifi_client_t){.name = "MacBook"};
    status.clients[3] = (dash_wifi_client_t){.name = "iPad"};
    status.clients[4] = (dash_wifi_client_t){.name = "Watch"};
    dash_ui_set_wifi_status(&status);
    assert(text("Hotspot devices: 5/5") && text("MacBook") && text("iPad") && text("Watch"));
    status.count = 2;
    status.clients[1].name[0] = '\0';
    dash_ui_set_wifi_status(&status);
    assert(text("02:00:00:00:00:01") && !text("Watch"));
    status.count = 1;
    dash_ui_set_wifi_status(&status);
    assert(text("Hotspot devices: 1/5") && !text("02:00:00:00:00:01"));

    /* Offline, the device card explains why instead of listing devices. */
    dash_wifi_status_t offline = status;
    offline.online = offline.list_valid = offline.extension_known = false;
    offline.check_valid = true;
    offline.stage = DASH_WIFI_STAGE_AUTH;
    offline.reason = 5;
    offline.retry_s = 38;
    dash_ui_set_wifi_status(&offline);
    assert(shown("Why it is offline") && shown("Extension hotspot full") && shown("Code 5 | retry in 38 s"));
    assert(!shown("Kiki main board"));
    offline.connecting = true;
    dash_ui_set_wifi_status(&offline);
    assert(shown("Code 5 | retrying..."));

    /* The route card's second line reports the extension firmware. */
    status.ext_fw = DASH_EXT_FW_MISMATCH;
    dash_ui_set_wifi_status(&status);
    assert(shown("Extension firmware differs") && shown("Kiki main board") && !shown("Why it is offline"));
    status.ext_ota = DASH_EXT_OTA_SENDING;
    status.ext_ota_pct = 42;
    dash_ui_set_wifi_status(&status);
    assert(shown("Updating extension 42%"));
    status.ext_fw = DASH_EXT_FW_MATCH;
    status.ext_ota = DASH_EXT_OTA_IDLE;
    status.ext_ota_pct = 0;
    dash_ui_set_wifi_status(&status);
    assert(shown("Extension upstream online"));

    dash_muse_msg_t alert;
    dash_ui_hotspot_msg(false, "iPad", 3, 0, &alert);
    assert(alert.src == DASH_SRC_EXT && alert.kind == DASH_MSG_ATTENTION &&
           !strcmp(alert.text, "New device on the hotspot: iPad (3/5)"));
    dash_ui_hotspot_msg(true, "02:1A:7C:00:3E:91", 5, 0, &alert);
    assert(alert.kind == DASH_MSG_INFO && strstr(alert.text, "02:1A:7C:00:3E:91"));

    tap(120, 271);
    assert(wifi_requests == 0);
    tap(62, 234);
    assert(wifi_requests == 0);
    tap(120, 271);
    tap(170, 234);
    assert(wifi_requests == 1 && wifi_direct && text("Switching..."));
    tap(120, 271);
    assert(wifi_requests == 1);
    status.direct = true;
    dash_ui_set_wifi_status(&status);
    assert(text("Connected to campus") && text("Hotspot list unavailable") && !text("Kiki main board"));
    tap(120, 271);
    assert(wifi_requests == 2 && !wifi_direct);
    click();
    assert(dash_ui_get_tool() == DASH_TOOL_NONE);
    lv_indev_delete(finger);
}

static void test_plug_lock(lv_display_t *display)
{
    const char status[] = "{\"mihome\":{\"ok\":true,\"devices\":[{\"id\":\"plug\",\"kind\":\"switch\","
                          "\"online\":true,\"on\":true,\"protect_off\":true,\"power_w\":98.7,\"energy_kwh\":0.01}]}}";
    assert(dash_model_parse_mihome(&state, status, sizeof(status) - 1));
    dash_mi_dev_t *plug = &state.mi[0];
    assert(plug->metered && plug->protect_off && plug->power_dw == 987 && plug->energy_wh == 10);
    update();
    dash_ui_set_page(DASH_PAGE_MI, false);
    assert(text("Power 98.7 W / 0.01 kWh"));
    lv_indev_t *finger = lv_indev_create();
    lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(finger, display);
    lv_indev_set_read_cb(finger, touch_read);
    dash_ui_attach_indev(finger);
    run(200);

    int before = mi_requests;
    tap(197, 75);
    assert(find_label(lv_layer_top(), "Tap the lock first") && mi_requests == before);
    click();
    assert(mi_requests == before);
    tap(156, 75);
    run(5100);
    tap(197, 75);
    assert(mi_requests == before);
    tap(156, 75);
    dash_ui_set_page(DASH_PAGE_FLIGHTS, false);
    dash_ui_set_page(DASH_PAGE_MI, false);
    tap(197, 75);
    assert(mi_requests == before);

    tap(156, 75);
    tap(197, 75);
    assert(mi_requests == before + 1 && mi_on == 0);
    plug->on = false;
    update();
    tap(197, 75);
    assert(mi_requests == before + 2 && mi_on == 1);
    plug->on = true;
    update();
    tap(197, 75);
    assert(mi_requests == before + 2);
    lv_indev_delete(finger);
}

static uint8_t phase(uint8_t *percent)
{ bool night; uint8_t p; dash_ui_get_status(&night, &p, percent); return p; }
static uint32_t health_hash(void)
{
    lv_refr_now(NULL);
    uint32_t h = 2166136261u;
    for (int y = 56; y < 305; ++y)
        for (int x = 0; x < 240; ++x) h = (h ^ pixels[y*240+x]) * 16777619u;
    return h;
}
static void gesture(int dir, unsigned gap)
{
    for (int i = 0; i < 4; ++i) {
        dash_ui_knob(DASH_KNOB_TURN, i % 2 ? -dir : dir);
        if (i != 3) run(gap);
    }
}

static void record_sound(dash_sfx_t id)
{
    assert(id > DASH_SFX_NONE && id < DASH_SFX_COUNT);
    ++sound_count[id];
}

static void complete_pomodoro(int64_t now, unsigned chimes)
{
    uint8_t percent;
    assert(phase(&percent) == DASH_POMO_IDLE);
    dash_ui_pomo_toggle();
    ticks += 15 * 60000;
    dash_ui_update(&state, now);
    assert(phase(&percent) == DASH_POMO_BREAK && sound_count[DASH_SFX_POMO_DONE] == chimes);
    dash_ui_update(&state, now);
    ticks += 5 * 60000;
    dash_ui_update(&state, now + 300);
    assert(phase(&percent) == DASH_POMO_IDLE && sound_count[DASH_SFX_POMO_DONE] == chimes);
}

static void test_speaker(lv_display_t *display)
{
    dash_ui_set_lang(DASH_LANG_EN);
    dash_ui_open_tool(DASH_TOOL_POMODORO);
    lv_obj_t *reset = find_label(lv_screen_active(), "Reset");
    assert(reset);
    lv_obj_send_event(lv_obj_get_parent(reset), LV_EVENT_CLICKED, NULL);
    dash_ui_pomo_duration_restore(15);
    dash_ui_levels_restore(100, 50, false);
    dash_ui_focus_restore(NULL);
    dash_ui_debug_night(0);
    dash_ui_set_sfx_cb(record_sound);

    dash_ui_set_page(DASH_PAGE_ROOM, false);
    dash_ui_focus_choose(DASH_FOCUS_QUIET);
    run(2500);
    lv_indev_t *finger = lv_indev_create();
    lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(finger, display);
    lv_indev_set_read_cb(finger, touch_read);
    dash_ui_attach_indev(finger);
    tap(165, 118);
    assert(dash_cat_reacting() == DASH_CAT_REACT_TOUCH && sound_count[DASH_SFX_PET] == 1);
    tap(165, 118);
    assert(sound_count[DASH_SFX_PET] == 1); /* one sound across repeated taps during the reaction */
    lv_indev_delete(finger);
    run(1800);
    click();
    assert(sound_count[DASH_SFX_PET] == 2);
    run(1800);
    assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    gesture(1, 100);
    assert(dash_cat_reacting() == DASH_CAT_REACT_PET && sound_count[DASH_SFX_PET] == 3);
    gesture(-1, 100);
    assert(sound_count[DASH_SFX_PET] == 3);

    dash_ui_set_page(DASH_PAGE_SERVERS, false);
    complete_pomodoro(utc, 0); /* quiet suppresses the automatic chime */
    dash_ui_focus_choose(DASH_FOCUS_OFF);
    dash_ui_set_lang(DASH_LANG_ZH);
    complete_pomodoro(utc, 1);
    dash_ui_levels_restore(100, 50, true);
    complete_pomodoro(utc, 1);
    dash_ui_levels_restore(100, 0, false);
    complete_pomodoro(utc, 1);
    dash_ui_levels_restore(100, 50, false);
    dash_ui_debug_night(1);
    complete_pomodoro(utc, 1);
    dash_ui_debug_night(0);
    dash_ui_focus_choose(DASH_FOCUS_SLEEP);
    complete_pomodoro(utc, 1);
    dash_ui_focus_restore(NULL);
    dash_ui_update(&state, utc + 7199);
    complete_pomodoro(utc + 7200, 1); /* a sleep window beginning on the very update that ends focus */
    dash_ui_set_sfx_cb(NULL);
}

/* The room, the arcade, the clock and the control center act on a single click at
 * once; other screens wait 350 ms for a possible triple click (test above). */
static void test_immediate_clicks(void)
{
    dash_ui_set_page(DASH_PAGE_ROOM, false);
    run(6000);
    assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    dash_ui_knob(DASH_KNOB_CLICK, 0);
    assert(dash_cat_reacting() != DASH_CAT_REACT_NONE);

    dash_ui_open_tool(DASH_TOOL_ARCADE);
    run(100);
    assert(!text(dash_tr(S_FISH_READY)));
    dash_ui_knob(DASH_KNOB_CLICK, 0); /* the menu's first game */
    assert(text(dash_tr(S_FISH_READY)));
    for (int i = 0; i < 3; ++i) dash_ui_knob(DASH_KNOB_CLICK, 0); /* no triple click home */
    assert(dash_ui_get_page() == DASH_PAGE_TOOLS && dash_ui_get_tool() == DASH_TOOL_ARCADE);
    run(400);
    assert(dash_ui_get_page() == DASH_PAGE_TOOLS && dash_ui_get_tool() == DASH_TOOL_ARCADE);

    dash_ui_set_page(DASH_PAGE_ROOM, false);
    run(6000);
    dash_clock_ui_show(lv_screen_active());
    assert(dash_clock_ui_is_open());
    dash_ui_knob(DASH_KNOB_CLICK, 0);
    assert(!dash_clock_ui_is_open());

    dash_cc_ui_open(lv_screen_active(), false);
    assert(dash_cc_ui_is_open());
    dash_ui_knob(DASH_KNOB_CLICK, 0);
    run(600); /* the panel slides away */
    assert(!dash_cc_ui_is_open());
}

int main(void)
{
    knob_button_t button = {0};
    assert(knob_button_update(&button, true, 0, 10) == KNOB_BUTTON_NONE);
    assert(knob_button_update(&button, true, 0, 710) == KNOB_BUTTON_NONE);
    assert(knob_button_update(&button, true, 1, 720) == KNOB_BUTTON_NONE);
    assert(knob_button_update(&button, false, 0, 800) == KNOB_BUTTON_RELEASE);
    assert(knob_button_update(&button, true, 0, 1000) == KNOB_BUTTON_NONE);
    assert(knob_button_update(&button, false, 0, 1100) == KNOB_BUTTON_CLICK);
    assert(knob_button_update(&button, true, 0, 2000) == KNOB_BUTTON_NONE);
    assert(knob_button_update(&button, false, 0, 2600) == KNOB_BUTTON_LONG);
    assert(knob_button_update(&button, true, 0, UINT32_MAX-100) == KNOB_BUTTON_NONE);
    assert(knob_button_update(&button, false, 1, 600) == KNOB_BUTTON_RELEASE);

    lv_init(); lv_tick_set_cb(clock_ms);
    lv_display_t *d = lv_display_create(240, 320);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    dash_ui_create(d, DASH_LANG_EN);
    dash_state_init(&state);
    state.clock_valid = true;
    dash_ui_set_pomo_duration_cb(duration_saved);
    dash_ui_set_pomo_cb(totals_saved);
    update();

    /* All pages remain reachable by holding, with wrap in either direction. */
    dash_ui_knob(DASH_KNOB_HOLD_TURN, -1); assert(dash_ui_get_page() == DASH_PAGE_PROXY);
    dash_ui_knob(DASH_KNOB_HOLD_TURN, DASH_UI_PAGES+1); assert(dash_ui_get_page() == DASH_PAGE_ROOM);
    dash_ui_set_page(DASH_PAGE_TOOLS, false);
    dash_ui_knob(DASH_KNOB_TURN, -1);
    click(); assert(dash_ui_get_tool() == DASH_TOOL_WIFI);
    click(); assert(dash_ui_get_tool() == DASH_TOOL_NONE);
    test_wifi_tool(d);
    dash_ui_knob(DASH_KNOB_TURN, 1);
    click(); assert(dash_ui_get_tool() == DASH_TOOL_POMODORO);
    dash_ui_pomo_duration_restore(27); update(); assert(text("Focus: 25 min"));
    dash_ui_knob(DASH_KNOB_TURN, INT_MIN); assert(text("Focus: 15 min"));
    dash_ui_knob(DASH_KNOB_TURN, INT_MAX); assert(text("Focus: 60 min"));
    dash_ui_knob(DASH_KNOB_TURN, -9); assert(text("Focus: 15 min"));
    dash_ui_knob(DASH_KNOB_TURN, 1); run(500);
    dash_ui_knob(DASH_KNOB_TURN, 1); run(600); assert(duration_saves == 0);
    run(450); assert(duration_saves == 1 && saved_duration == 25);
    dash_ui_pomo_duration_restore(15); update();
    click();
    uint8_t pct; assert(phase(&pct) == DASH_POMO_FOCUS && pct == 0);
    dash_ui_knob(DASH_KNOB_HOLD_TURN, 1);
    assert(dash_ui_get_page() == DASH_PAGE_MAIL && dash_ui_get_tool() == DASH_TOOL_NONE);
    ticks += 300000; update(); assert(phase(&pct) == DASH_POMO_FOCUS && pct == 33);
    dash_ui_open_tool(DASH_TOOL_POMODORO);
    dash_ui_knob(DASH_KNOB_TURN, 9);
    assert(text("Next focus: 60 min") && phase(&pct) == DASH_POMO_FOCUS && pct == 33);
    click(); assert(phase(&pct) == DASH_POMO_PAUSED);
    uint8_t paused = pct; ticks += 300000; update();
    assert(phase(&pct) == DASH_POMO_PAUSED && pct == paused);
    dash_ui_knob(DASH_KNOB_TURN, -9);
    dash_ui_set_lang(DASH_LANG_ZH); dash_ui_set_lang(DASH_LANG_EN);
    assert(dash_ui_get_tool() == DASH_TOOL_POMODORO);
    assert(text("Next focus: 15 min") && phase(&pct) == DASH_POMO_PAUSED && pct == paused);
    click();
    ticks += 600000; update();
    assert(phase(&pct) == DASH_POMO_BREAK && saved_count == 1 && saved_minutes == 15);
    dash_ui_knob(DASH_KNOB_TURN, 9); assert(text("Next focus: 60 min"));
    ticks += 300001; update(); assert(phase(&pct) == DASH_POMO_IDLE);
    click();
    ticks += 900000; update(); assert(phase(&pct) == DASH_POMO_FOCUS && pct == 25);
    dash_ui_set_page(1, false);
    dash_ui_knob(DASH_KNOB_LONG, 0); assert(phase(&pct) == DASH_POMO_PAUSED);
    dash_ui_knob(DASH_KNOB_LONG, 0); assert(phase(&pct) == DASH_POMO_FOCUS);

    /* Lamp bursts coalesce, and leaving commits before page navigation. */
    state.have_mi = state.mi_ok = true; state.mi_count = 1;
    state.mi[0] = (dash_mi_dev_t){.kind=DASH_MI_LAMP, .online=true, .on=true, .bri=50};
    snprintf(state.mi[0].id, sizeof(state.mi[0].id), "lamp");
    snprintf(state.mi[0].name_en, sizeof(state.mi[0].name_en), "Desk");
    dash_ui_set_mi_cb(mi_request); update(); dash_ui_set_page(5, false);
    triple_click();
    dash_ui_set_page(DASH_PAGE_MAIL, false);
    dash_ui_knob(DASH_KNOB_CLICK, 0);
    dash_ui_set_page(DASH_PAGE_MI, false);
    run(360);
    assert(mi_requests == 0); /* Neither the triple-click nor the old page's click toggles the lamp. */
    dash_ui_knob(DASH_KNOB_TURN, 1); run(200);
    dash_ui_knob(DASH_KNOB_TURN, 2); run(200); assert(mi_requests == 0);
    run(300); assert(mi_requests == 1 && mi_on == 1 && mi_bri == 65);
    dash_ui_knob(DASH_KNOB_TURN, 1);
    dash_ui_knob(DASH_KNOB_HOLD_TURN, 1);
    assert(dash_ui_get_page() == 6 && mi_requests == 2 && mi_bri == 70);
    run(1000); assert(mi_requests == 2);
    state.mi[0].online = false; update(); dash_ui_set_page(5, false);
    dash_ui_knob(DASH_KNOB_TURN, 1); run(1000); assert(mi_requests == 2);
    state.mi[0].online = true; update();
    dash_ui_knob(DASH_KNOB_TURN, INT_MAX); run(600); assert(mi_bri == 100);
    dash_ui_knob(DASH_KNOB_TURN, INT_MIN); run(600); assert(mi_bri == 1);
    int before = mi_requests;
    click(); assert(mi_requests == before+1 && mi_on == 0);
    state.mi[0].on = false;
    update();
    test_plug_lock(d);

    /* Long mail is read continuously; fast detents accumulate instead of being lost. */
    state.muse_count = DASH_MAX_MUSE;
    for (int i = 0; i < DASH_MAX_MUSE; ++i) {
        state.muse[i].src = DASH_SRC_KIKI; state.muse[i].ts = utc;
        memset(state.muse[i].text, 'W', sizeof(state.muse[i].text)-1);
        state.muse[i].text[sizeof(state.muse[i].text)-1] = 0;
    }
    update(); dash_ui_set_page(4, false); run(300);
    lv_obj_t *body = find_label(lv_screen_active(), state.muse[0].text); assert(body);
    lv_obj_t *list = lv_obj_get_parent(lv_obj_get_parent(body));
    dash_ui_knob(DASH_KNOB_TURN, 1); dash_ui_knob(DASH_KNOB_TURN, 1);
    dash_ui_knob(DASH_KNOB_TURN, 1); run(1000);
    assert(dash_ui_get_page() == 4 && lv_obj_get_scroll_y(list) == 96);
    update(); assert(lv_obj_get_scroll_y(list) == 96);
    dash_ui_knob(DASH_KNOB_TURN, INT_MAX); run(1000);
    assert(lv_obj_get_scroll_bottom(list) == 0 && dash_ui_get_page() == 4);
    dash_ui_knob(DASH_KNOB_TURN, INT_MIN); run(1000); assert(lv_obj_get_scroll_y(list) == 0);
    state.muse_count = 0; update(); dash_ui_knob(DASH_KNOB_TURN, 20); run(1000);
    assert(lv_obj_get_scroll_y(list) == 0);

    state.flights.have = state.flights.configured = state.flights.ok = true;
    state.flights.fetched_at = utc; state.flights.count = 3;
    for (int i = 0; i < 3; ++i) {
        snprintf(state.flights.aircraft[i].hex, 7, "%06d", i+1);
        snprintf(state.flights.aircraft[i].flight, 9, "TEST%d", i+1);
        state.flights.aircraft[i].observed_at = utc;
    }
    update(); dash_ui_set_page(6, false); assert(text("TEST1"));
    dash_ui_knob(DASH_KNOB_TURN, 1); assert(text("TEST2") && dash_ui_get_page() == 6);
    dash_ui_knob(DASH_KNOB_TURN, -2); assert(text("TEST3"));
    dash_flight_t swap = state.flights.aircraft[0];
    state.flights.aircraft[0] = state.flights.aircraft[2]; state.flights.aircraft[2] = swap;
    update(); assert(text("TEST3")); /* reordering keeps the selected identity */
    state.flights.count = 1; update(); dash_ui_knob(DASH_KNOB_TURN, -20); assert(text("TEST3"));
    state.flights.count = 0; update(); dash_ui_knob(DASH_KNOB_TURN, 1); assert(dash_ui_get_page() == 6);

    dash_ui_open_tool(DASH_TOOL_HEALTH); run(300); uint32_t activity = health_hash();
    dash_ui_knob(DASH_KNOB_TURN, 1); run(300); uint32_t sleep = health_hash();
    dash_ui_knob(DASH_KNOB_TURN, 1); run(300); uint32_t body_hash = health_hash();
    assert(activity != sleep && sleep != body_hash && body_hash != activity);
    dash_ui_knob(DASH_KNOB_TURN, 1); run(300); assert(health_hash() == activity);
    dash_ui_knob(DASH_KNOB_TURN, -1); run(300); assert(health_hash() == body_hash);
    dash_ui_set_lang(DASH_LANG_ZH); dash_ui_set_lang(DASH_LANG_EN); run(300);
    assert(health_hash() == body_hash);

    dash_sit_status_t radar = {.link = DASH_SIT_LINK_LIVE, .phase = DASH_SIT_PRESENT,
                              .enabled = true, .elapsed_s = 1694, .distance_cm = 86, .range_cm = 120};
    dash_ui_set_sit_status(&radar);
    dash_ui_open_tool(DASH_TOOL_SIT);
    assert(text("In range") && text("Online") && text("86 cm") && text("Range 120 cm"));
    radar.phase = DASH_SIT_AWAY;
    radar.distance_cm = 0;
    dash_ui_set_sit_status(&radar);
    assert(text("Away") && text("No target"));
    radar.link = DASH_SIT_LINK_STALE;
    dash_ui_set_sit_status(&radar);
    assert(text("Signal lost") && !text("No target"));
    click(); assert(dash_ui_get_tool() == DASH_TOOL_NONE);

    /* Four alternating runs, using capture times, not queue-drain times. */
    dash_ui_set_page(0, false); run(8000);
    gesture(1, 400); assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    for (int i = 0; i < 4; ++i)
        dash_ui_knob_at(DASH_KNOB_TURN, i % 2 ? -1 : 1, ticks - (uint32_t)(3-i)*400);
    assert(dash_cat_reacting() == DASH_CAT_REACT_NONE); /* queued events retain their real gaps */
    run(500);
    dash_ui_knob(DASH_KNOB_TURN, 3); dash_ui_knob(DASH_KNOB_TURN, 2);
    dash_ui_knob(DASH_KNOB_TURN, -1); dash_ui_knob(DASH_KNOB_TURN, 1);
    assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    dash_ui_knob(DASH_KNOB_TURN, -1); assert(dash_cat_reacting() == DASH_CAT_REACT_PET);
    run(4100); gesture(-1, 100); assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    run(2100); gesture(-1, 100); assert(dash_cat_reacting() == DASH_CAT_REACT_PET);
    run(6200);
    dash_ui_knob_at(DASH_KNOB_TURN, 1, ticks-600);
    dash_ui_knob_at(DASH_KNOB_TURN, -1, ticks-2000); /* out-of-order/stale input */
    dash_ui_knob(DASH_KNOB_TURN, 1); dash_ui_knob(DASH_KNOB_TURN, -1);
    assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    dash_ui_set_page(1, false); dash_ui_set_page(0, false);
    dash_ui_knob(DASH_KNOB_TURN, 1); dash_ui_knob(DASH_KNOB_TURN, -1);
    assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    dash_ui_knob(DASH_KNOB_HOLD_TURN, 0);
    dash_ui_knob(DASH_KNOB_TURN, 1); dash_ui_knob(DASH_KNOB_TURN, -1);
    assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    dash_ui_show_muse("Priority", utc, 6000); gesture(1, 100);
    assert(dash_cat_reacting() == DASH_CAT_REACT_MUSE); run(8100);
    dash_ui_debug_flyover(); run(100); assert(dash_flight_ui_scene_active());
    gesture(-1, 100); assert(dash_cat_reacting() == DASH_CAT_REACT_NONE);
    dash_flight_ui_interrupt();
    state.ota = (dash_ota_status_t){.phase=DASH_OTA_DOWNLOADING, .received=42, .total=100};
    update(); gesture(1, 100); dash_ui_knob(DASH_KNOB_HOLD_TURN, 1);
    assert(dash_ui_get_page() == 0 && dash_cat_reacting() == DASH_CAT_REACT_NONE);
    state.ota.phase = DASH_OTA_IDLE; update(); run(3000);
    ticks = UINT32_MAX-200; gesture(-1, 100);
    assert(dash_cat_reacting() == DASH_CAT_REACT_PET); /* monotonic wraparound */

    dash_ui_set_action_cb(action_request);
    state.have_hub = true;
    state.run_count = DASH_MAX_RUNS;
    for (int i = 0; i < state.run_count; ++i) {
        state.runs[i] = (dash_run_t){.id = 100 + i, .attempt = 1, .state = DASH_RUN_SUCCESS};
    }
    update();
    dash_ui_set_page(1, false);
    dash_ui_knob(DASH_KNOB_TURN, 4);
    dash_run_t newer = state.runs[0];
    state.runs[0] = state.runs[4];
    state.runs[4] = newer;
    update();
    click();
    assert(action_query.run_id == 104);
    uint32_t stale = action_seq;
    dash_ui_knob(DASH_KNOB_HOLD_TURN, 1);
    assert(dash_ui_get_page() == 2 && !action_query.run_id);
    dash_ui_set_page(1, false);
    dash_ui_knob(DASH_KNOB_TURN, 1);
    dash_ui_knob(DASH_KNOB_CLICK, 0);
    assert(!action_query.run_id); /* here a click waits for a possible triple click */
    run(360);
    assert(action_query.run_id == 101);
    dash_action_page_t reply = {.count = 1, .total = 1, .items = {{.id = 99, .name = "Test job"}}};
    dash_ui_action_reply(stale, &reply);
    assert(text("Loading...") && !text("Test job"));
    dash_ui_action_reply(action_seq, &reply);
    assert(text("Test job"));
    click();
    assert(action_query.run_id == 101 && action_query.job_id == 99);
    dash_ui_set_lang(DASH_LANG_ZH);
    assert(!action_query.run_id && !text("Test job"));

    click();
    assert(action_query.run_id == 101);
    triple_click();
    assert(!action_query.run_id);
    for (int page = DASH_PAGE_ROOM; page < DASH_UI_PAGES; ++page) {
        dash_ui_set_page(page, false);
        triple_click();
    }
    uint8_t pomo_phase = phase(&pct);
    for (int tool = DASH_TOOL_POMODORO; tool < DASH_TOOL_COUNT; ++tool) {
        if (tool == DASH_TOOL_ARCADE) continue; /* clicks act at once there: test_immediate_clicks */
        dash_ui_open_tool((dash_tool_t)tool);
        triple_click();
    }
    assert(phase(&pct) == pomo_phase);

    dash_ui_set_page(DASH_PAGE_MAIL, false);
    for (unsigned i = 0; i < 3; ++i)
        dash_ui_knob_at(DASH_KNOB_CLICK, 0, ticks - (2 - i) * 400);
    assert(dash_ui_get_page() == DASH_PAGE_MAIL);
    run(360);
    for (unsigned i = 0; i < 3; ++i)
        dash_ui_knob_at(DASH_KNOB_CLICK, 0, ticks - (2 - i) * 250);
    assert(dash_ui_get_page() == DASH_PAGE_ROOM); /* A backlogged queue still uses release times. */

    dash_ui_set_page(DASH_PAGE_PROXY, false);
    dash_ui_proxy_set_tab(0);
    dash_ui_knob(DASH_KNOB_TURN, 1); assert(dash_proxy_ui_get_tab() == 1);
    dash_ui_knob(DASH_KNOB_TURN, -2); assert(dash_proxy_ui_get_tab() == 2);
    click();
    assert(dash_proxy_ui_get_tab() == 2 && dash_ui_get_page() == DASH_PAGE_PROXY);
    test_immediate_clicks(); /* before test_speaker, which ends in a sleep window */
    test_speaker(d);
    puts("knob button, context, timing, pomo accounting, lamp, scroll, selection and priority passed");
    return 0;
}
