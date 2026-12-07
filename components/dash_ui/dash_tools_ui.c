#include "dash_tools_ui.h"

#include <stdio.h>
#include <string.h>

#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_spectrum_ui.h"
#include "dash_theme.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh16)
LV_FONT_DECLARE(dash_font_zh20)

enum { ICON_SIZE = 16, CARD_W = 106, CARD_H = 52, CARD_X = 10, CARD_DX = 114, CARD_Y = 34, CARD_DY = 60,
       SEGMENTS = 6, SEGMENT_W = 33, MENU_FOCUS_MS = 10000 };

/* One silhouette per tool at native pixel scale. q is the chair's radar echo. */
static const char pixels[DASH_TOOL_COUNT][ICON_SIZE][ICON_SIZE + 1] = {
    [DASH_TOOL_POMODORO] = {
        "................", ".........g......", "........gg......", "....gggggggg....",
        "...rrrgggrrrr...", "..rrrrrrrrrrrr..", "..rRrrrrrrrrrr..", ".rRRrrrwrrrrrsr.",
        ".rRrrrrwrrrrrsr.", ".rrrrrrwwwrrssr.", ".rrrrrrrrrrrssr.", "..rrrrrrrrrssr..",
        "..srrrrrrrssr...", "...ssssssssr....", ".....sssss......", "................",
    },
    [DASH_TOOL_CALENDAR] = {
        "................", "....B......B....", "....B......B....", "..bbBbbbbbbBbb..",
        "..bBBBBBBBBBBb..", "..bBBBBBBBBBBb..", "..bwwwwwwwwwwb..", "..bwwwwwwwwwwb..",
        "..bwwbBwbBwwwb..", "..bwwbBwbBwwwb..", "..bwwwwwwwwwwb..", "..bwwBBrRwwwwb..",
        "..bwwBBrRwwwwb..", "..bwwwwwwwwwwb..", "..bbbbbbbbbbbb..", "................",
    },
    [DASH_TOOL_SIT] = {
        "................", "................", "..dddd..........", "..dccd......q...",
        "..dCcd.......q..", "..dCcd....q...q.", "..dCcd.....q..q.", "..dCcd......q.q.",
        "..dCccccccd.q...", "..dCCCCCCCCd....", "..dddddddddd....", "...dd....dd.....",
        "...dd....dd.....", "...d......d.....", "................", "................",
    },
    [DASH_TOOL_HEALTH] = {
        "................", "................", "....hh....hh....", "...hhhh..hhhh...",
        "..hHhhhhhhhhhh..", "..hHhhwhhhhhhh..", "..hhhwhwhhwhhh..", "..hwwhhwhwhwwh..",
        "...hhhhhwphhp...", "....hhhhhhhpp...", ".....hhhhpp.....", "......hhpp......",
        ".......hp.......", "................", "................", "................",
    },
    [DASH_TOOL_ARCADE] = {
        "................", "................", "................", "....aaaaaaaa....",
        "..aaAAAAAAAAaa..", ".aAAAAAAAAAAAAa.", ".aAAwAAAAAAyAAa.", ".aAwwwAAAAoAyAa.",
        ".aAAwAAAAAAoAAa.", ".aAAAAAAAAAAAAa.", ".aAAAAaaaaAAAAa.", ".aAAAa....aAAAa.",
        "..aaa......aaa..", "................", "................", "................",
    },
    [DASH_TOOL_SIGN] = {
        "................", ".......nn.......", "......k..k......", ".....k....k.....",
        "....k......k....", "..uuuuuuuuuuuu..", ".uUUUUUUUUUUUUu.", ".uUwwwUwwwwwUUu.",
        ".uUUUUUUUUUUUUu.", ".uUwwwwwUwwwUUu.", ".uUUUUUUUUUUUUu.", "..uuuuuuuuuuuu..",
        "................", "................", "................", "................",
    },
    [DASH_TOOL_MUSIC] = {
        "................", "................", ".....vvvvvvvvv..", ".....vVVVVVVVv..",
        ".....vv.....vv..", ".....vv.....vv..", ".....vv.....vv..", ".....vv.....vv..",
        ".....vv.....vv..", "..vvvvv..vvvvv..", ".vVVvvv.vVVvvv..", ".vVvvvv.vVvvvv..",
        "..vvvv...vvvv...", "................", "................", "................",
    },
    [DASH_TOOL_WIFI] = {
        "................", "................", "................", "....BBBBBBBB....",
        "..BBBBBBBBBBBB..", ".BBB........BBB.", "BB...BBBBBB...BB", "....BBBBBBBB....",
        "...BB......BB...", "......BBBB......", ".....BBBBBB.....", "................",
        ".......BB.......", "......BBBB......", ".......BB.......", "................",
    },
};

static const dash_str_t names[DASH_TOOL_COUNT] = {
    [DASH_TOOL_POMODORO] = S_TOOL_POMO,
    [DASH_TOOL_CALENDAR] = S_TOOL_CALENDAR,
    [DASH_TOOL_SIT] = S_TOOL_SIT,
    [DASH_TOOL_HEALTH] = S_TOOL_HEALTH,
    [DASH_TOOL_ARCADE] = S_TOOL_ARCADE,
    [DASH_TOOL_SIGN] = S_TOOL_SIGN,
    [DASH_TOOL_MUSIC] = S_TOOL_MUSIC,
    [DASH_TOOL_WIFI] = S_TOOL_WIFI,
};

static const uint32_t tile_ink[DASH_TOOL_COUNT] = {
    [DASH_TOOL_POMODORO] = T_BAD,
    [DASH_TOOL_CALENDAR] = T_INFO,
    [DASH_TOOL_SIT] = T_GOOD,
    [DASH_TOOL_HEALTH] = 0xC2A7FA,
    [DASH_TOOL_ARCADE] = 0xB48CFF,
    [DASH_TOOL_SIGN] = 0xFF8A75,
    [DASH_TOOL_MUSIC] = 0xC2A7FA,
    [DASH_TOOL_WIFI] = T_INFO,
};

static dash_pix_t menu_icons[DASH_TOOL_COUNT];
static lv_obj_t *menu_cards[DASH_TOOL_COUNT];
static lv_obj_t *focused_card;
static lv_timer_t *focus_timer;

static struct {
    lv_obj_t *phase, *elapsed_label, *progress, *reminder, *link, *link_dot, *distance, *range;
    dash_pix_t chair, elapsed;
    uint32_t echo;
    int filled;
    char last_elapsed[24];
} seat;

static struct {
    lv_obj_t *route, *detail, *count, *clients[DASH_WIFI_CLIENTS];
    lv_obj_t *why, *hint, *foot;
    lv_obj_t *action, *action_label, *confirm;
    dash_wifi_status_t status;
} wifi_pane;
static dash_ui_wifi_cb_t wifi_cb;

static lv_obj_t *block(lv_obj_t *p, int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *caption(lv_obj_t *p, int x, int y, int w, const lv_font_t *font,
                         uint32_t ink, lv_text_align_t align, const char *text)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(ink), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_text(l, text);
    return l;
}

static void set_value(lv_obj_t *l, const char *text)
{
    if (strcmp(lv_label_get_text(l), text)) lv_label_set_text(l, text);
}

static void draw_icon(dash_pix_t *pic, dash_tool_t tool, int scale, uint32_t echo)
{
    static const uint32_t palette[128] = {
        ['g'] = T_GOOD, ['r'] = T_BAD, ['R'] = 0xFFB39D, ['s'] = 0xB74754,
        ['B'] = T_INFO, ['b'] = 0x3D6B8E, ['w'] = T_TEXT,
        ['C'] = 0x9EE5C1, ['c'] = 0x64B69A, ['d'] = 0x377461,
        ['H'] = 0xDEC9FF, ['h'] = 0xB48CFF, ['p'] = 0x8056B6,
        ['A'] = 0xB48CFF, ['a'] = 0x6F4FB0, ['y'] = T_WARN, ['o'] = T_GOOD,
        ['n'] = 0x9C6B4E, ['k'] = 0x8A8398, ['u'] = 0xE26D5A, ['U'] = 0xFF8A75,
        ['v'] = 0xC2A7FA, ['V'] = 0xEBDDFF,
    };
    dash_pix_clear(pic, 0);
    for (int y = 0; y < ICON_SIZE; ++y) {
        for (int x = 0; x < ICON_SIZE; ++x) {
            unsigned char c = (unsigned char)pixels[tool][y][x];
            uint32_t color = c == 'q' ? echo : palette[c];
            if (color) dash_pix_rect(pic, x * scale, y * scale, scale, scale, dash_argb(color));
        }
    }
    dash_pix_commit(pic);
}

static void tool_clicked(lv_event_t *e)
{
    dash_ui_open_tool((dash_tool_t)(intptr_t)lv_event_get_user_data(e));
}

void dash_tools_ui_create(lv_obj_t *parent)
{
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    caption(parent, 10, 3, 220, zh ? &dash_font_zh20 : &lv_font_montserrat_20,
            T_TEXT, LV_TEXT_ALIGN_LEFT, dash_tr(S_TOOLS_TITLE));
    /* Eight 106 x 52 cards (about 19 x 9 mm on the panel), icon left, name right. The grid
     * ends at y 266 of the 282 px tile, so the menu never scrolls and a vertical swipe
     * stays free for the room <-> Tools shortcut. */
    const lv_font_t *font = zh ? &dash_font_zh16 : &lv_font_montserrat_12;
    const int text_h = lv_font_get_line_height(font);
    for (int i = DASH_TOOL_POMODORO; i < DASH_TOOL_COUNT; ++i) {
        int index = i - DASH_TOOL_POMODORO;
        int x = CARD_X + (index % 2) * CARD_DX, y = CARD_Y + (index / 2) * CARD_DY;
        block(parent, x + 2, y + 2, CARD_W, CARD_H, T_SHADOW, T_RADIUS);
        lv_obj_t *b = menu_cards[i] = block(parent, x, y, CARD_W, CARD_H, T_CARD, T_RADIUS);
        lv_obj_set_style_bg_color(b, lv_color_hex(T_LINE), LV_STATE_PRESSED);
        lv_obj_set_clickable(b, true);
        lv_obj_add_event_cb(b, tool_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        dash_pix_t *icon = &menu_icons[i];
        if (dash_pix_create(icon, b, ICON_SIZE * 2, ICON_SIZE * 2)) {
            lv_obj_set_pos(icon->img, 8, (CARD_H - ICON_SIZE * 2) / 2);
            draw_icon(icon, (dash_tool_t)i, 2, T_GOOD);
        }
        caption(b, 40, (CARD_H - text_h) / 2, CARD_W - 41, font, tile_ink[i], LV_TEXT_ALIGN_CENTER,
                dash_tr(names[i]));
    }
}

void dash_menu_focus_clear(void)
{
    if (focused_card) {
        lv_obj_set_style_border_width(focused_card, 0, 0);
        focused_card = NULL;
    }
    if (focus_timer) {
        lv_timer_delete(focus_timer);
        focus_timer = NULL;
    }
}

static void focus_timeout(lv_timer_t *timer)
{
    (void)timer;
    dash_menu_focus_clear();
}

void dash_menu_focus_show(lv_obj_t *card)
{
    if (!card) return;
    if (focus_timer) {
        lv_timer_reset(focus_timer);
    } else {
        focus_timer = lv_timer_create(focus_timeout, MENU_FOCUS_MS, NULL);
        if (!focus_timer) return;
    }
    if (focused_card == card) return;
    if (focused_card) lv_obj_set_style_border_width(focused_card, 0, 0);
    focused_card = card;
    lv_obj_set_style_border_color(card, lv_color_hex(T_WARN), 0);
    lv_obj_set_style_border_width(card, 2, 0);
}

void dash_tools_ui_focus(dash_tool_t tool)
{
    if (tool > DASH_TOOL_NONE && tool < DASH_TOOL_COUNT) dash_menu_focus_show(menu_cards[tool]);
    else dash_menu_focus_clear();
}

void dash_ui_set_wifi_cb(dash_ui_wifi_cb_t cb)
{
    wifi_cb = cb;
}

static bool can_switch_wifi(const dash_wifi_status_t *status)
{
    if (!wifi_cb || status->busy || !status->paired) return false;
    if (status->direct) return true;
    return status->online && status->extension_known && status->have_profile &&
           (!status->held || status->held_by_main);
}

static void request_wifi(bool direct)
{
    if (!can_switch_wifi(&wifi_pane.status)) return;
    if (wifi_cb(direct)) {
        dash_wifi_status_t pending = wifi_pane.status;
        pending.busy = true;
        pending.phase = direct ? DASH_WIFI_PAUSING : DASH_WIFI_CONNECTING_HOTSPOT;
        dash_wifi_ui_update(&pending);
    }
}

static void wifi_action_clicked(lv_event_t *event)
{
    if (!can_switch_wifi(&wifi_pane.status)) return;
    if (wifi_pane.status.direct) request_wifi(false);
    else lv_obj_set_hidden(wifi_pane.confirm, false);
}

static void wifi_confirm_clicked(lv_event_t *event)
{
    lv_obj_set_hidden(wifi_pane.confirm, true);
    if (lv_event_get_user_data(event)) request_wifi(true);
}

static lv_obj_t *wifi_button(lv_obj_t *parent, int x, int y, int w, uint32_t ink)
{
    lv_obj_t *b = block(parent, x, y, w, 39, T_CARD, T_RADIUS);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(ink), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(T_LINE), LV_STATE_PRESSED);
    lv_obj_set_clickable(b, true);
    return b;
}

static void spectrum_clicked(lv_event_t *event)
{
    (void)event;
    dash_ui_open_spectrum();
}

void dash_wifi_ui_create(lv_obj_t *parent)
{
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    const lv_font_t *small = zh ? &dash_font_zh12 : &lv_font_montserrat_12;
    const lv_font_t *body = zh ? &dash_font_zh16 : &lv_font_montserrat_14;
    caption(parent, DASH_TOOL_TITLE_X, 3, 95, &lv_font_montserrat_20,
            T_TEXT, LV_TEXT_ALIGN_LEFT, dash_tr(S_TOOL_WIFI));
    lv_obj_t *spectrum = wifi_button(parent, 146, 1, 84, T_GOOD);
    lv_obj_set_height(spectrum, 30);
    lv_obj_set_ext_click_area(spectrum, 6);
    caption(spectrum, 1, (28 - lv_font_get_line_height(small)) / 2, 80, small,
            T_GOOD, LV_TEXT_ALIGN_CENTER, dash_tr(S_SPEC_ENTRY));
    lv_obj_add_event_cb(spectrum, spectrum_clicked, LV_EVENT_CLICKED, NULL);

    block(parent, 12, 40, 220, 58, T_SHADOW, T_RADIUS);
    lv_obj_t *route = block(parent, 10, 38, 220, 58, T_CARD, T_RADIUS);
    wifi_pane.route = caption(route, 11, 9, 198, body, T_TEXT, LV_TEXT_ALIGN_LEFT, "");
    wifi_pane.detail = caption(route, 11, 34, 198, small, T_MUTED, LV_TEXT_ALIGN_LEFT, "");

    /* Five 19 px rows (the full hotspot) between the route card and the button. */
    block(parent, 12, 106, 220, 124, T_SHADOW, T_RADIUS);
    lv_obj_t *devices = block(parent, 10, 104, 220, 124, T_CARD, T_RADIUS);
    wifi_pane.count = caption(devices, 11, 6, 198, small, T_INFO, LV_TEXT_ALIGN_LEFT, "");
    for (int i = 0; i < DASH_WIFI_CLIENTS; ++i) {
        wifi_pane.clients[i] = caption(devices, 11, 24 + i * 19, 198, body, T_TEXT, LV_TEXT_ALIGN_LEFT, "");
        lv_label_set_long_mode(wifi_pane.clients[i], LV_LABEL_LONG_MODE_DOTS);
    }
    /* Offline, the same card explains why instead of listing hotspot devices. */
    wifi_pane.why = caption(devices, 11, 24, 198, body, T_TEXT, LV_TEXT_ALIGN_LEFT, "");
    lv_label_set_long_mode(wifi_pane.why, LV_LABEL_LONG_MODE_DOTS);
    wifi_pane.hint = caption(devices, 11, 48, 198, small, T_MUTED, LV_TEXT_ALIGN_LEFT, "");
    lv_obj_set_height(wifi_pane.hint, 3 * lv_font_get_line_height(small));
    lv_label_set_long_mode(wifi_pane.hint, LV_LABEL_LONG_MODE_WRAP);
    wifi_pane.foot = caption(devices, 11, 100, 198, small, T_MUTED, LV_TEXT_ALIGN_LEFT, "");
    lv_label_set_long_mode(wifi_pane.foot, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_hidden(wifi_pane.why, true);
    lv_obj_set_hidden(wifi_pane.hint, true);
    lv_obj_set_hidden(wifi_pane.foot, true);

    wifi_pane.action = wifi_button(parent, 10, 236, 220, T_LINE);
    wifi_pane.action_label = caption(wifi_pane.action, 2, 10, 214, body, T_ACCENT, LV_TEXT_ALIGN_CENTER, "");
    lv_obj_add_event_cb(wifi_pane.action, wifi_action_clicked, LV_EVENT_CLICKED, NULL);

    wifi_pane.confirm = block(parent, 0, 34, DASH_UI_W, 246, T_BG, 0);
    lv_obj_set_clickable(wifi_pane.confirm, true);
    lv_obj_t *dialog = block(wifi_pane.confirm, 10, 38, 220, 174, T_CARD, T_RADIUS);
    caption(dialog, 11, 12, 198, body, T_TEXT, LV_TEXT_ALIGN_LEFT, dash_tr(S_WIFI_DIRECT));
    lv_obj_t *explanation = caption(dialog, 11, 45, 198, body, T_MUTED, LV_TEXT_ALIGN_LEFT, dash_tr(S_WIFI_ASK));
    lv_obj_set_height(explanation, 71);
    lv_label_set_long_mode(explanation, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *cancel = wifi_button(dialog, 10, 121, 95, T_LINE);
    lv_obj_t *confirm = wifi_button(dialog, 115, 121, 95, T_ACCENT);
    caption(cancel, 2, 10, 89, body, T_TEXT, LV_TEXT_ALIGN_CENTER, dash_tr(S_WIFI_CANCEL));
    caption(confirm, 2, 10, 89, body, T_ACCENT, LV_TEXT_ALIGN_CENTER, dash_tr(S_WIFI_CONFIRM));
    lv_obj_add_event_cb(cancel, wifi_confirm_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(confirm, wifi_confirm_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    lv_obj_set_hidden(wifi_pane.confirm, true);
}

/* Title and hint for each offline explanation. */
static const dash_str_t fault_text[DASH_WIFI_FAULT_COUNT][2] = {
    [DASH_WIFI_FAULT_HOTSPOT_FULL] = {S_WF_HOTSPOT_FULL, S_WF_HOTSPOT_FULL_H},
    [DASH_WIFI_FAULT_HOTSPOT_MISSING] = {S_WF_HOTSPOT_MISSING, S_WF_HOTSPOT_MISSING_H},
    [DASH_WIFI_FAULT_HOTSPOT_PASSWORD] = {S_WF_HOTSPOT_PASSWORD, S_WF_HOTSPOT_PASSWORD_H},
    [DASH_WIFI_FAULT_HOTSPOT_NO_IP] = {S_WF_HOTSPOT_NO_IP, S_WF_HOTSPOT_NO_IP_H},
    [DASH_WIFI_FAULT_CAMPUS_MISSING] = {S_WF_CAMPUS_MISSING, S_WF_CAMPUS_MISSING_H},
    [DASH_WIFI_FAULT_CAMPUS_SECURITY] = {S_WF_CAMPUS_SECURITY, S_WF_CAMPUS_SECURITY_H},
    [DASH_WIFI_FAULT_CAMPUS_REJECTED] = {S_WF_CAMPUS_REJECTED, S_WF_CAMPUS_REJECTED_H},
    [DASH_WIFI_FAULT_CAMPUS_FULL] = {S_WF_CAMPUS_FULL, S_WF_CAMPUS_FULL_H},
    [DASH_WIFI_FAULT_CAMPUS_NO_IP] = {S_WF_CAMPUS_NO_IP, S_WF_CAMPUS_NO_IP_H},
    [DASH_WIFI_FAULT_NO_PROFILE] = {S_WF_NO_PROFILE, S_WF_NO_PROFILE_H},
    [DASH_WIFI_FAULT_CLOCK] = {S_WF_CLOCK, S_WF_CLOCK_H},
    [DASH_WIFI_FAULT_SIGNAL_LOST] = {S_WF_SIGNAL_LOST, S_WF_SIGNAL_LOST_H},
    [DASH_WIFI_FAULT_TIMEOUT] = {S_WF_TIMEOUT, S_WF_TIMEOUT_H},
    [DASH_WIFI_FAULT_SCAN] = {S_WF_SCAN, S_WF_SCAN_H},
    [DASH_WIFI_FAULT_OTHER] = {S_WF_OTHER, S_WF_OTHER_H},
};

static void show_obj(lv_obj_t *o, bool visible)
{
    if (lv_obj_is_hidden(o) == visible) lv_obj_set_hidden(o, !visible);
}

static void set_ink(lv_obj_t *l, uint32_t hex)
{
    lv_color_t c = lv_color_hex(hex);
    if (!lv_color_eq(c, lv_obj_get_style_text_color(l, 0))) lv_obj_set_style_text_color(l, c, 0);
}

/* Extension firmware line for the route card, or NULL. Sets the ink to use. */
static const char *ext_line(const dash_wifi_status_t *status, char *buf, size_t n, uint32_t *ink)
{
    unsigned pct = status->ext_ota_pct > 100 ? 100 : status->ext_ota_pct;
    *ink = T_ACCENT;
    switch ((dash_ext_ota_phase_t)status->ext_ota) {
    case DASH_EXT_OTA_DOWNLOADING: snprintf(buf, n, dash_tr(S_WIFI_EXT_DL_FMT), pct); return buf;
    case DASH_EXT_OTA_SENDING: snprintf(buf, n, dash_tr(S_WIFI_EXT_SEND_FMT), pct); return buf;
    case DASH_EXT_OTA_REBOOTING: return dash_tr(S_WIFI_EXT_REBOOT);
    case DASH_EXT_OTA_SUCCEEDED: *ink = T_GOOD; return dash_tr(S_WIFI_EXT_DONE);
    case DASH_EXT_OTA_FAILED: *ink = T_BAD; return dash_tr(S_WIFI_EXT_FAILED);
    case DASH_EXT_OTA_ROLLED_BACK: *ink = T_BAD; return dash_tr(S_WIFI_EXT_ROLLED);
    case DASH_EXT_OTA_IDLE: break;
    }
    *ink = T_WARN;
    if (status->ext_fw == DASH_EXT_FW_MISMATCH) return dash_tr(S_WIFI_EXT_MISMATCH);
    if (status->ext_fw == DASH_EXT_FW_TOO_OLD) return dash_tr(S_WIFI_EXT_TOO_OLD);
    return NULL;
}

static void wifi_explain(const dash_wifi_status_t *status, dash_wifi_fault_t fault)
{
    char buf[64];
    set_ink(wifi_pane.count, T_BAD);
    set_value(wifi_pane.count, dash_tr(S_WIFI_WHY));
    set_value(wifi_pane.why, dash_tr(fault_text[fault][0]));
    set_value(wifi_pane.hint, dash_tr(fault_text[fault][1]));
    const int reason = status->reason, retry = status->retry_s;
    if (status->connecting) {
        if (reason) snprintf(buf, sizeof(buf), dash_tr(S_WIFI_CODE_NOW_FMT), reason);
        else snprintf(buf, sizeof(buf), "%s", dash_tr(S_WIFI_NOW));
    } else if (retry >= 0) {
        if (reason) snprintf(buf, sizeof(buf), dash_tr(S_WIFI_CODE_RETRY_FMT), reason, retry);
        else snprintf(buf, sizeof(buf), dash_tr(S_WIFI_RETRY_FMT), retry);
    } else if (reason) {
        snprintf(buf, sizeof(buf), dash_tr(S_WIFI_CODE_FMT), reason);
    } else {
        buf[0] = '\0';
    }
    set_value(wifi_pane.foot, buf);
}

void dash_wifi_ui_update(const dash_wifi_status_t *status)
{
    wifi_pane.status = *status;
    dash_str_t route = status->direct ? (status->online ? S_WIFI_VIA_CAMPUS : S_WIFI_WAIT_CAMPUS) :
                       status->online ? S_WIFI_VIA_EXT : status->paired ? S_WIFI_WAIT_EXT : S_WIFI_UNPAIRED;
    dash_str_t detail = status->held ? S_WIFI_EXT_HELD :
                        status->extension_known ? (status->upstream ? S_WIFI_EXT_UP : S_WIFI_EXT_DOWN) :
                        S_WIFI_EXT_OLD;
    if (!status->direct && !status->have_profile && status->paired) detail = S_WIFI_NO_PROFILE;
    switch (status->phase) {
    case DASH_WIFI_PAUSING: detail = S_WIFI_PAUSING; break;
    case DASH_WIFI_CONNECTING_DIRECT: route = S_WIFI_WAIT_CAMPUS; detail = S_WIFI_EXT_HELD; break;
    case DASH_WIFI_CONNECTING_HOTSPOT: route = S_WIFI_WAIT_EXT; detail = S_WIFI_RETURNING; break;
    case DASH_WIFI_EXTENSION_UNAVAILABLE: detail = S_WIFI_NO_ACK; break;
    case DASH_WIFI_DIRECT_FAILED: detail = S_WIFI_FAILED; break;
    default: break;
    }
    set_value(wifi_pane.route, dash_tr(route));
    char buf[DASH_WIFI_NAME + 16];
    uint32_t ext_ink = T_MUTED;
    const char *ext = status->phase == DASH_WIFI_IDLE ? ext_line(status, buf, sizeof(buf), &ext_ink) : NULL;
    set_ink(wifi_pane.detail, ext ? ext_ink : T_MUTED);
    set_value(wifi_pane.detail, ext ? ext : status->direct && !status->busy && status->paired ?
              dash_tr(S_WIFI_EXT_HELD) : dash_tr(detail));

    const dash_wifi_fault_t fault = dash_wifi_status_fault(status);
    show_obj(wifi_pane.why, fault != DASH_WIFI_FAULT_NONE);
    show_obj(wifi_pane.hint, fault != DASH_WIFI_FAULT_NONE);
    show_obj(wifi_pane.foot, fault != DASH_WIFI_FAULT_NONE);
    for (unsigned i = 0; i < DASH_WIFI_CLIENTS; ++i) show_obj(wifi_pane.clients[i], fault == DASH_WIFI_FAULT_NONE);
    if (fault != DASH_WIFI_FAULT_NONE) {
        wifi_explain(status, fault);
    } else if (status->list_valid && !status->direct) {
        set_ink(wifi_pane.count, T_INFO);
        snprintf(buf, sizeof(buf), dash_tr(S_WIFI_LIST_FMT), (unsigned)status->count,
                 (unsigned)DASH_WIFI_CLIENTS);
        set_value(wifi_pane.count, buf);
    } else {
        set_ink(wifi_pane.count, T_INFO);
        set_value(wifi_pane.count, dash_tr(S_WIFI_LIST_UNAVAILABLE));
    }
    for (unsigned i = 0; i < DASH_WIFI_CLIENTS; ++i) {
        const dash_wifi_client_t *client = &status->clients[i];
        const uint8_t *mac = client->mac;
        const char *name = "";
        if (!status->direct && status->list_valid && i < status->count) {
            if (client->is_main) name = dash_tr(S_WIFI_MAIN);
            else if (client->name[0]) name = client->name;
            else {
                snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                         mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
                name = buf;
            }
        }
        set_value(wifi_pane.clients[i], name);
    }

    bool enabled = can_switch_wifi(status);
    if (!enabled && !lv_obj_is_hidden(wifi_pane.confirm)) {
        lv_obj_set_hidden(wifi_pane.confirm, true);
    }
    lv_color_t ink = lv_color_hex(enabled ? T_ACCENT : T_MUTED);
    if (!lv_color_eq(ink, lv_obj_get_style_text_color(wifi_pane.action_label, 0))) {
        lv_obj_set_style_text_color(wifi_pane.action_label, ink, 0);
    }
    set_value(wifi_pane.action_label, dash_tr(status->busy ? S_WIFI_BUSY :
                                            status->direct ? S_WIFI_HOTSPOT : S_WIFI_DIRECT));
}

void dash_wifi_ui_destroy(void)
{
    dash_spectrum_ui_destroy();
    memset(&wifi_pane, 0, sizeof(wifi_pane));
}

void dash_wifi_ui_open_spectrum(const dash_spectrum_t *spectrum)
{
    if (!wifi_pane.confirm || !lv_obj_is_hidden(wifi_pane.confirm)) return;
    dash_spectrum_ui_open(lv_obj_get_parent(wifi_pane.confirm));
    dash_spectrum_ui_update(spectrum);
}

static void progress_rect(lv_layer_t *layer, int x, int y, int w, uint32_t color)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_hex(color);
    dsc.radius = 2;
    lv_area_t a = {x, y, x + w - 1, y + 12};
    lv_draw_rect(layer, &dsc, &a);
}

static void draw_progress(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t area;
    lv_obj_get_coords(seat.progress, &area);
    for (int i = 0; i < SEGMENTS; ++i) {
        int x = area.x1 + i * (SEGMENT_W + 4);
        int filled = seat.filled - i * SEGMENT_W;
        if (filled < SEGMENT_W) progress_rect(layer, x, area.y1, SEGMENT_W, T_LINE);
        if (filled > 0) {
            progress_rect(layer, x, area.y1, filled < SEGMENT_W ? filled : SEGMENT_W, T_ACCENT);
        }
    }
}

void dash_sit_ui_create(lv_obj_t *parent)
{
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    const lv_font_t *small = zh ? &dash_font_zh12 : &lv_font_montserrat_12;
    const lv_font_t *body = zh ? &dash_font_zh16 : &lv_font_montserrat_14;
    caption(parent, DASH_TOOL_TITLE_X, 3, 180, zh ? &dash_font_zh20 : &lv_font_montserrat_20,
            T_TEXT, LV_TEXT_ALIGN_LEFT, dash_tr(S_TOOL_SIT));

    block(parent, 12, 44, 220, 114, T_SHADOW, T_RADIUS);
    lv_obj_t *hero = block(parent, 10, 42, 220, 114, T_CARD, T_RADIUS);
    if (dash_pix_create(&seat.chair, hero, ICON_SIZE * 5, ICON_SIZE * 5)) {
        lv_obj_set_pos(seat.chair.img, 8, 17);
    }
    if (dash_pix_create(&seat.elapsed, hero, 122, 32)) {
        lv_obj_set_pos(seat.elapsed.img, 88, 30);
    } else {
        seat.elapsed_label = caption(hero, 88, 32, 122, &lv_font_montserrat_20, T_TEXT, LV_TEXT_ALIGN_RIGHT, "");
    }
    seat.phase = caption(hero, 88, 76, 122, body, T_MUTED, LV_TEXT_ALIGN_RIGHT, "");

    seat.progress = block(parent, 11, 172, 218, 13, T_BG, 0);
    lv_obj_add_event_cb(seat.progress, draw_progress, LV_EVENT_DRAW_MAIN, NULL);
    seat.reminder = caption(parent, 11, 190, 95, small, T_ACCENT, LV_TEXT_ALIGN_LEFT, "");
    char goal[24];
    snprintf(goal, sizeof(goal), dash_tr(S_SIT_TARGET_FMT), (unsigned)(DASH_SIT_REMIND_MS / 60000));
    caption(parent, 118, 190, 110, small, T_MUTED, LV_TEXT_ALIGN_RIGHT, goal);

    block(parent, 12, 217, 220, 55, T_SHADOW, T_RADIUS);
    lv_obj_t *radar = block(parent, 10, 215, 220, 55, T_CARD, T_RADIUS);
    caption(radar, 11, 8, 78, &lv_font_montserrat_12, T_MUTED, LV_TEXT_ALIGN_LEFT, "LD2402");
    seat.link_dot = block(radar, 98, 13, 6, 6, T_GREY, 2);
    seat.link = caption(radar, 113, 8, 96, small, T_TEXT, LV_TEXT_ALIGN_LEFT, "");
    block(radar, 11, 27, 198, 1, T_LINE, 0);
    seat.distance = caption(radar, 11, 32, 88, body, T_TEXT, LV_TEXT_ALIGN_LEFT, "");
    seat.range = caption(radar, 102, 34, 107, small, T_MUTED, LV_TEXT_ALIGN_RIGHT, "");
}

static void update_elapsed(uint32_t seconds, bool valid)
{
    char elapsed[sizeof(seat.last_elapsed)];
    unsigned min = (unsigned)(seconds / 60), sec = (unsigned)(seconds % 60);
    if (!valid) snprintf(elapsed, sizeof(elapsed), "--:--");
    else if (min >= 60) snprintf(elapsed, sizeof(elapsed), "%u:%02u:%02u", min / 60, min % 60, sec);
    else snprintf(elapsed, sizeof(elapsed), "%02u:%02u", min, sec);
    if (!strcmp(seat.last_elapsed, elapsed)) return;
    strcpy(seat.last_elapsed, elapsed);
    if (!seat.elapsed.px) {
        set_value(seat.elapsed_label, elapsed);
        return;
    }
    int scale = 4;
    while (dash_pix_text_width(elapsed, scale) > seat.elapsed.w - 2 && scale > 1) --scale;
    int x = seat.elapsed.w - dash_pix_text_width(elapsed, scale) - 2;
    int y = (seat.elapsed.h - 7 * scale) / 2 - 1;
    dash_pix_clear(&seat.elapsed, 0);
    dash_pix_text(&seat.elapsed, elapsed, x + 2, y + 2, scale, dash_argb(T_SHADOW));
    dash_pix_text(&seat.elapsed, elapsed, x, y, scale, dash_argb(T_TEXT));
    dash_pix_commit(&seat.elapsed);
}

void dash_sit_ui_update(const dash_sit_status_t *status)
{
    static const dash_str_t link_text[] = {S_SIT_WAITING, S_SIT_ONLINE, S_SIT_STALE, S_SIT_ERROR};
    static const uint32_t link_colors[] = {T_GREY, T_GOOD, T_WARN, T_BAD};
    bool live = status->link == DASH_SIT_LINK_LIVE;
    bool timing = live && status->enabled;
    update_elapsed(status->elapsed_s, timing);

    const char *phase = "";
    uint32_t echo = T_LINE;
    if (!status->enabled) phase = dash_tr(S_SIT_TIMER_OFF);
    else if (live) {
        switch (status->phase) {
        case DASH_SIT_PRESENT: phase = dash_tr(S_SIT_IN_RANGE); echo = T_GOOD; break;
        case DASH_SIT_ENTERING: phase = dash_tr(S_SIT_CHECKING); echo = T_INFO; break;
        case DASH_SIT_AWAY: phase = dash_tr(S_SIT_AWAY); echo = T_WARN; break;
        case DASH_SIT_IDLE:
            if (status->distance_cm) phase = dash_tr(S_SIT_OUTSIDE);
            break;
        }
    }
    set_value(seat.phase, phase);
    if (seat.chair.px && seat.echo != echo) {
        seat.echo = echo;
        draw_icon(&seat.chair, DASH_TOOL_SIT, 5, echo);
    }

    unsigned target = DASH_SIT_REMIND_MS / 1000;
    unsigned elapsed = timing ? status->elapsed_s : 0;
    if (elapsed > target) elapsed = target;
    int filled = (int)(elapsed * SEGMENTS * SEGMENT_W / target);
    if (filled != seat.filled) {
        seat.filled = filled;
        lv_obj_invalidate(seat.progress);
    }
    set_value(seat.reminder, timing && status->reminded ? dash_tr(S_SIT_REMINDED) : "");

    set_value(seat.link, dash_tr(link_text[status->link]));
    lv_color_t ink = lv_color_hex(link_colors[status->link]);
    if (!lv_color_eq(lv_obj_get_style_bg_color(seat.link_dot, 0), ink)) {
        lv_obj_set_style_bg_color(seat.link_dot, ink, 0);
    }
    char value[30];
    if (live && status->distance_cm) {
        snprintf(value, sizeof(value), "%u cm", (unsigned)status->distance_cm);
        set_value(seat.distance, value);
    } else {
        set_value(seat.distance, live ? dash_tr(S_SIT_NO_TARGET) : "-");
    }
    snprintf(value, sizeof(value), dash_tr(S_SIT_RANGE_FMT), (unsigned)status->range_cm);
    set_value(seat.range, value);
}

void dash_sit_ui_destroy(void)
{
    dash_pix_destroy(&seat.chair);
    dash_pix_destroy(&seat.elapsed);
    memset(&seat, 0, sizeof(seat));
}

void dash_tools_ui_destroy(void)
{
    dash_menu_focus_clear();
    for (int i = DASH_TOOL_POMODORO; i < DASH_TOOL_COUNT; ++i) dash_pix_destroy(&menu_icons[i]);
    memset(menu_cards, 0, sizeof(menu_cards));
}
