#include "dash_proxy_ui.h"
#include "dash_i18n.h"
#include "dash_theme.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh16)
LV_FONT_DECLARE(dash_font_zh20)

#define TABS 3
#define TRANSIT_ROWS 5
#define TAB_Y 100

typedef struct {
    char name[16], value[12];
    uint32_t color;
} target_row_t;

typedef struct {
    char name[32], region[8], delay[12], rate[8];
    uint32_t color;
} transit_row_t;

typedef struct {
    int tab;
    bool details, reported, offline;
    dash_str_t status;
    uint32_t status_color, hop_color[3], ip_color;
    char hop[3][20], delays[2][12], summary[96];
    char ip[40], ip_status[12], rtt_range[36];
    target_row_t targets[DASH_PROXY_MAX_TARGETS];
    uint32_t graph_hash;
    char xray[36], listener[20], errors[16], conns[36], rates[32];
    char pct[3][6], uptime[24], quota[40], age[32], expected[56];
    uint8_t usage[3], traffic;
    uint32_t traffic_color;
    int transit_count;
    char transit_up[24];
    transit_row_t transits[TRANSIT_ROWS];
} presentation_t;

static struct {
    lv_obj_t *panel, *hit[TABS];
    const dash_proxy_t *data;
    int64_t now;
    int tab;
    presentation_t view;
} proxy;

static const dash_str_t tabs[] = {S_PROXY_TAB_CHAIN, S_PROXY_TAB_AWS, S_PROXY_TAB_TRANSIT};
static const char *const targets[] = {"OpenAI", "ChatGPT", "Claude", "Gemini", "Netflix", "Disney+"};

static const lv_font_t *small(void)
{
    return dash_i18n_get() == DASH_LANG_ZH ? &dash_font_zh12 : &lv_font_montserrat_12;
}

static void rect(lv_layer_t *layer, int x, int y, int w, int h, uint32_t color, int radius)
{
    if (w <= 0 || h <= 0) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = LV_OPA_COVER;
    d.radius = radius;
    lv_area_t a = {x, y, x+w-1, y+h-1};
    lv_draw_rect(layer, &d, &a);
}

static void label(lv_layer_t *layer, int x, int y, int w, int h, const lv_font_t *font,
                  uint32_t color, const char *text, lv_text_align_t align)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = font;
    if (font == &lv_font_montserrat_20) d.letter_space = -1;
    d.color = lv_color_hex(color);
    d.text = text;
    d.align = align;
    lv_area_t a = {x, y, x+w-1, y+h-1};
    lv_draw_label(layer, &d, &a);
}

static void card(lv_layer_t *layer, int x, int y, int w, int h)
{
    rect(layer, x, y+2, w, h, T_SHADOW, 8);
    rect(layer, x, y, w, h, T_CARD, 8);
}

static void bar(lv_layer_t *layer, int x, int y, int w, int h, int pct, uint32_t color)
{
    rect(layer, x, y, w, h, T_LINE, 3);
    rect(layer, x, y, w*pct/100, h, color, 3);
}

static void draw_topology(lv_layer_t *layer, int x, int y, const presentation_t *v)
{
    card(layer, x+10, y+28, 220, 66);
    static const char *const names[] = {NULL, "AWS", "AI"};
    for (int i = 0; i < 3; ++i) {
        int left = x+16+i*74;
        rect(layer, left, y+34, 60, 36, T_BG, 6);
        rect(layer, left+7, y+44, 6, 6, v->hop_color[i], 3);
        label(layer, left+17, y+39, 38, 16, small(), T_TEXT,
              i ? names[i] : dash_tr(S_PROXY_HOP), LV_TEXT_ALIGN_LEFT);
        label(layer, left, y+54, 60, 15, small(), T_MUTED, v->hop[i], LV_TEXT_ALIGN_CENTER);
    }
    for (int i = 0; i < 2; ++i) {
        int left = x+77+i*74;
        rect(layer, left, y+51, 10, 2, T_MUTED, 0);
        rect(layer, left+8, y+49, 2, 6, T_MUTED, 0);
        rect(layer, left+10, y+51, 2, 2, T_MUTED, 0);
        label(layer, left-17, y+27, 46, 15, &lv_font_montserrat_12, T_INFO,
              v->delays[i], LV_TEXT_ALIGN_CENTER);
    }
    label(layer, x+16, y+75, 208, 17, small(), T_MUTED, v->summary, LV_TEXT_ALIGN_LEFT);
}

static void draw_sparkline(lv_layer_t *layer, int x, int y, const dash_proxy_t *s)
{
    rect(layer, x, y, 204, 38, T_BG, 4);
    int lo = 60000, hi = 0;
    for (int i = 0; i < s->rtt_hist_len; ++i) {
        int ms = s->rtt_hist[i];
        if (!ms) continue;
        if (ms < lo) lo = ms;
        if (ms > hi) hi = ms;
    }
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(T_GOOD);
    line.width = 1;
    bool previous = false;
    for (int i = 0; i < s->rtt_hist_len; ++i) {
        int ms = s->rtt_hist[i];
        int px = x+201-(s->rtt_hist_len-1-i)*199/(DASH_PROXY_HIST-1);
        if (!ms) {
            rect(layer, px, y+31, 2, 4, T_BAD, 0);
            previous = false;
            continue;
        }
        int py = y+(hi == lo ? 19 : 33-(ms-lo)*28/(hi-lo));
        line.p2 = (lv_point_precise_t){px, py};
        if (previous) lv_draw_line(layer, &line);
        else rect(layer, px, py, 2, 2, T_GOOD, 0);
        line.p1 = line.p2;
        previous = true;
    }
}

static void draw_chain(lv_layer_t *layer, int x, int y, const presentation_t *v)
{
    label(layer, x+18, y+136, 42, 16, small(), T_MUTED, dash_tr(S_PROXY_EXIT_IP), LV_TEXT_ALIGN_LEFT);
    label(layer, x+62, y+136, 112, 16, &lv_font_montserrat_12, T_TEXT, v->ip, LV_TEXT_ALIGN_LEFT);
    label(layer, x+174, y+136, 48, 16, small(), v->ip_color, v->ip_status, LV_TEXT_ALIGN_RIGHT);
    rect(layer, x+18, y+154, 204, 1, T_LINE, 0);
    label(layer, x+18, y+190, 76, 14, small(), T_MUTED, dash_tr(S_PROXY_EGRESS), LV_TEXT_ALIGN_LEFT);
    rect(layer, x+97, y+197, 125, 1, T_LINE, 0);
    for (int i = 0; i < DASH_PROXY_MAX_TARGETS; ++i) {
        int left = x+18+i%2*104, top = y+(i < 4 ? 158+i/2*16 : 204);
        const target_row_t *r = &v->targets[i];
        rect(layer, left, top+5, 6, 6, r->color, 3);
        label(layer, left+9, top, 56, 15, &lv_font_montserrat_12, i < 4 ? T_TEXT : T_MUTED,
              r->name, LV_TEXT_ALIGN_LEFT);
        label(layer, left+62, top, 38, 15, &lv_font_montserrat_12, r->color, r->value, LV_TEXT_ALIGN_RIGHT);
    }
    label(layer, x+18, y+219, 102, 14, small(), T_MUTED, dash_tr(S_PROXY_RTT_HOUR), LV_TEXT_ALIGN_LEFT);
    label(layer, x+120, y+219, 102, 14, &lv_font_montserrat_12, T_MUTED, v->rtt_range, LV_TEXT_ALIGN_RIGHT);
    if (proxy.data) draw_sparkline(layer, x+18, y+234, proxy.data);
}

static void draw_aws(lv_layer_t *layer, int x, int y, const presentation_t *v)
{
    label(layer, x+18, y+136, 88, 16, small(), T_TEXT, v->xray, LV_TEXT_ALIGN_LEFT);
    label(layer, x+111, y+136, 45, 16, small(), T_MUTED, v->listener, LV_TEXT_ALIGN_LEFT);
    label(layer, x+161, y+136, 61, 16, small(), T_MUTED, v->errors, LV_TEXT_ALIGN_RIGHT);
    label(layer, x+18, y+156, 106, 16, small(), T_TEXT, v->conns, LV_TEXT_ALIGN_LEFT);
    label(layer, x+121, y+156, 101, 16, small(), T_MUTED, v->rates, LV_TEXT_ALIGN_RIGHT);
    const char *names[] = {"CPU", dash_tr(S_PROXY_MEMORY), dash_tr(S_PROXY_DISK)};
    for (int i = 0; i < 3; ++i) {
        int left = x+18+i%2*108, top = y+176+i/2*22;
        label(layer, left, top, 53, 14, small(), T_MUTED, names[i], LV_TEXT_ALIGN_LEFT);
        label(layer, left+54, top, 42, 14, &lv_font_montserrat_12, T_TEXT, v->pct[i], LV_TEXT_ALIGN_RIGHT);
        bar(layer, left, top+14, 96, 4, v->usage[i], T_INFO);
    }
    label(layer, x+126, y+198, 96, 14, small(), T_MUTED, dash_tr(S_PROXY_UPTIME), LV_TEXT_ALIGN_LEFT);
    label(layer, x+126, y+211, 96, 14, small(), T_TEXT, v->uptime, LV_TEXT_ALIGN_LEFT);
    label(layer, x+18, y+224, 94, 15, small(), T_MUTED, dash_tr(S_PROXY_TRAFFIC), LV_TEXT_ALIGN_LEFT);
    label(layer, x+112, y+224, 110, 15, &lv_font_montserrat_12, T_TEXT, v->quota, LV_TEXT_ALIGN_RIGHT);
    bar(layer, x+18, y+240, 204, 10, v->traffic, v->traffic_color);
    label(layer, x+18, y+257, 89, 15, small(), v->offline ? T_BAD : T_MUTED, v->age, LV_TEXT_ALIGN_LEFT);
    label(layer, x+104, y+257, 118, 15, small(), T_MUTED, v->expected, LV_TEXT_ALIGN_RIGHT);
}

static void draw_transits(lv_layer_t *layer, int x, int y, const presentation_t *v)
{
    label(layer, x+18, y+136, 113, 16, small(), T_TEXT, dash_tr(S_PROXY_TRANSIT_TCP), LV_TEXT_ALIGN_LEFT);
    label(layer, x+139, y+136, 83, 16, small(), T_MUTED, v->transit_up, LV_TEXT_ALIGN_RIGHT);
    for (int i = 0; i < v->transit_count; ++i) {
        int top = y+153+i*20;
        const transit_row_t *r = &v->transits[i];
        rect(layer, x+16, top+6, 6, 6, r->color, 3);
        label(layer, x+26, top+2, 30, 15, &lv_font_montserrat_12, T_INFO, r->region, LV_TEXT_ALIGN_LEFT);
        label(layer, x+56, top, 103, 19, &dash_font_zh16, T_TEXT, r->name, LV_TEXT_ALIGN_LEFT);
        label(layer, x+146, top+2, 43, 15, &dash_font_zh12, r->color, r->delay, LV_TEXT_ALIGN_RIGHT);
        label(layer, x+191, top+2, 36, 15, &lv_font_montserrat_12, T_MUTED, r->rate, LV_TEXT_ALIGN_RIGHT);
    }
}

static void draw(lv_event_t *event)
{
    lv_area_t a;
    lv_obj_get_coords(proxy.panel, &a);
    int x = a.x1, y = a.y1;
    lv_layer_t *layer = lv_event_get_layer(event);
    const presentation_t *v = &proxy.view;
    const lv_font_t *title = dash_i18n_get() == DASH_LANG_ZH ? &dash_font_zh20 : &lv_font_montserrat_20;
    label(layer, x+10, y+2, 142, 24, title, T_TEXT, dash_tr(S_PROXY_TITLE), LV_TEXT_ALIGN_LEFT);
    rect(layer, x+152, y+4, 78, 18, v->status_color, 4);
    label(layer, x+152, y+6, 78, 16, small(), T_TEXT, dash_tr(v->status), LV_TEXT_ALIGN_CENTER);
    if (!v->details) return;
    draw_topology(layer, x, y, v);
    for (int i = 0; i < TABS; ++i) {
        int left = x+10+i*75;
        bool selected = v->tab == i;
        rect(layer, left, y+TAB_Y, 70, 24, selected ? T_LINE : T_CARD, 5);
        if (selected) rect(layer, left+5, y+TAB_Y+21, 60, 2, T_ACCENT, 1);
        label(layer, left, y+TAB_Y+4, 70, 16, small(), selected ? T_TEXT : T_MUTED,
              dash_tr(tabs[i]), LV_TEXT_ALIGN_CENTER);
    }
    card(layer, x+10, y+130, 220, v->tab == 2 ? 32+20*v->transit_count : 146);
    switch (v->tab) {
    case 0: draw_chain(layer, x, y, v); break;
    case 1: draw_aws(layer, x, y, v); break;
    case 2: draw_transits(layer, x, y, v); break;
    }
}

/* Labels are one line. Trim on a UTF-8 boundary before handing text to LVGL. */
static int text_width(const char *text, const lv_font_t *font)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, INT32_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static void fit(char *text, int width, const lv_font_t *font)
{
    size_t len = strlen(text);
    if (text_width(text, font) <= width) return;
    if (len < 3) {
        text[0] = '\0';
        return;
    }
    size_t pos = len-3;
    for (;;) {
        while (pos && ((unsigned char)text[pos] & 0xc0) == 0x80) --pos;
        unsigned char restore = (unsigned char)text[pos];
        memcpy(text+pos, "...", 4);
        if (text_width(text, font) <= width || !pos) break;
        text[pos--] = (char)restore;
    }
}

static void delay_text(char *out, size_t n, unsigned ms)
{
    if (!ms) snprintf(out, n, "--");
    else if (ms < 1000) snprintf(out, n, "%ums", ms);
    else snprintf(out, n, "%us", (ms+500)/1000);
}

static void bitrate(char out[12], uint32_t bps)
{
    if (bps >= 1000000) snprintf(out, 12, "%.1fM", (double)bps/1000000);
    else if (bps >= 1000) snprintf(out, 12, "%" PRIu32 "k", bps/1000);
    else snprintf(out, 12, "%" PRIu32, bps);
}

static uint32_t state_color(unsigned up, unsigned total)
{
    if (!total) return T_GREY;
    if (!up) return T_BAD;
    return up == total ? T_GOOD : T_WARN;
}

static unsigned transit_up(const dash_proxy_t *s, unsigned *best)
{
    unsigned up = 0;
    for (int i = 0; i < s->transit_count; ++i) {
        const dash_proxy_transit_t *t = &s->transits[i];
        if (!t->ok) continue;
        ++up;
        if (t->rtt_ms && (!*best || t->rtt_ms < *best)) *best = t->rtt_ms;
    }
    return up;
}

static void topology_view(presentation_t *v, const dash_proxy_t *s)
{
    unsigned fastest = 0, ai_fastest = 0, ai_up = 0, ai_total = 0;
    unsigned up = transit_up(s, &fastest);
    for (int i = 0; i < s->target_count; ++i) {
        const dash_proxy_target_t *t = &s->targets[i];
        if (t->is_stream) continue;
        ++ai_total;
        if (t->state != DASH_PTGT_OK) continue;
        ++ai_up;
        if (t->rtt_ms && (!ai_fastest || t->rtt_ms < ai_fastest)) ai_fastest = t->rtt_ms;
    }
    v->hop_color[0] = state_color(up, s->probe_at ? (unsigned)s->transit_count : 0);
    v->hop_color[1] = !s->probe_at ? T_GREY : !s->tls_ok || v->offline ? T_BAD : T_GOOD;
    v->hop_color[2] = v->offline ? T_GREY : state_color(ai_up, ai_total);
    if (s->probe_at) snprintf(v->hop[0], sizeof(v->hop[0]), "%u/%d", up, s->transit_count);
    else snprintf(v->hop[0], sizeof(v->hop[0]), "--");
    snprintf(v->hop[1], sizeof(v->hop[1]), ":443 %s", !s->probe_at ? "--" :
             s->tls_ok ? LV_SYMBOL_OK : LV_SYMBOL_CLOSE);
    snprintf(v->hop[2], sizeof(v->hop[2]), "%u/%u", ai_up, ai_total);
    delay_text(v->delays[0], sizeof(v->delays[0]), fastest);
    delay_text(v->delays[1], sizeof(v->delays[1]), ai_fastest);
    char direct[12];
    delay_text(direct, sizeof(direct), s->tcp_ok ? s->tcp_ms : 0);
    snprintf(v->summary, sizeof(v->summary), dash_tr(S_PROXY_SUMMARY_FMT), direct, (unsigned)s->conns, v->rates);
    fit(v->summary, 208, small());
}

static void chain_view(presentation_t *v, const dash_proxy_t *s)
{
    snprintf(v->ip, sizeof(v->ip), "%s", s->exit_ip[0] ? s->exit_ip : "--");
    fit(v->ip, 112, &lv_font_montserrat_12);
    v->ip_color = !s->exit_ip[0] || v->offline ? T_MUTED : s->ip_match ? T_GOOD : T_BAD;
    snprintf(v->ip_status, sizeof(v->ip_status), "%s", !s->exit_ip[0] || v->offline ? "--" :
             dash_tr(s->ip_match ? S_PROXY_IP_MATCH : S_PROXY_IP_DRIFT));
    for (size_t i = 0; i < sizeof(targets)/sizeof(targets[0]); ++i) {
        target_row_t *r = &v->targets[i];
        snprintf(r->name, sizeof(r->name), "%s", targets[i]);
        snprintf(r->value, sizeof(r->value), "--");
        r->color = T_GREY;
        for (int j = 0; j < s->target_count; ++j) {
            const dash_proxy_target_t *t = &s->targets[j];
            if (strcmp(targets[i], t->name)) continue;
            r->color = t->state == DASH_PTGT_OK ? T_GOOD : t->state == DASH_PTGT_WARN ? T_WARN : T_BAD;
            if (t->state == DASH_PTGT_OK) delay_text(r->value, sizeof(r->value), t->rtt_ms);
            else if (t->state == DASH_PTGT_FAIL) snprintf(r->value, sizeof(r->value), "FAIL");
            else if (i == 1 && t->code == 403) snprintf(r->value, sizeof(r->value), "CF");
            else snprintf(r->value, sizeof(r->value), "%d", t->code);
            if (v->offline) r->color = T_MUTED;
            break;
        }
    }
    unsigned lo = 0, hi = 0;
    uint32_t hash = 2166136261u;
    for (int i = 0; i < s->rtt_hist_len; ++i) {
        unsigned ms = s->rtt_hist[i];
        hash = (hash ^ (ms & 255u)) * 16777619u;
        hash = (hash ^ (ms >> 8)) * 16777619u;
        if (!ms) continue;
        if (!lo || ms < lo) lo = ms;
        if (ms > hi) hi = ms;
    }
    v->graph_hash = hash;
    if (hi) {
        unsigned cur = s->tcp_ok ? s->tcp_ms : 0;
        bool seconds = hi >= 1000 || cur >= 1000;
        char mid[12];
        if (!cur) snprintf(mid, sizeof(mid), "--");
        else if (seconds) snprintf(mid, sizeof(mid), "%.1f", cur/1000.0);
        else snprintf(mid, sizeof(mid), "%u", cur);
        if (seconds) snprintf(v->rtt_range, sizeof(v->rtt_range), "%.1f/%s/%.1fs", lo/1000.0, mid, hi/1000.0);
        else snprintf(v->rtt_range, sizeof(v->rtt_range), "%u/%s/%ums", lo, mid, hi);
        fit(v->rtt_range, 102, &lv_font_montserrat_12);
    }
}

static void aws_view(presentation_t *v, const dash_proxy_t *s)
{
    snprintf(v->xray, sizeof(v->xray), "%s", !v->reported ? "Xray --" :
             dash_tr(s->xray_ok ? S_PROXY_ACTIVE : S_PROXY_INACTIVE));
    snprintf(v->listener, sizeof(v->listener), ":443 %s",
             !v->reported ? "--" : s->listen_443 ? LV_SYMBOL_OK : LV_SYMBOL_CLOSE);
    if (s->xray_err < 0) snprintf(v->errors, sizeof(v->errors), "--");
    else snprintf(v->errors, sizeof(v->errors), dash_tr(S_PROXY_XRAY_ERR_FMT), (int)s->xray_err);
    if (!v->reported) snprintf(v->conns, sizeof(v->conns), "--");
    else snprintf(v->conns, sizeof(v->conns), dash_tr(S_PROXY_CONN_FMT), (unsigned)s->conns, (unsigned)s->peers);
    fit(v->conns, 106, small());
    const float values[] = {s->cpu_pct, s->mem_pct, s->disk_pct};
    for (int i = 0; i < 3; ++i) {
        unsigned pct = (unsigned)(values[i]+0.5f);
        v->usage[i] = (uint8_t)pct;
        if (!v->reported) snprintf(v->pct[i], sizeof(v->pct[i]), "--");
        else snprintf(v->pct[i], sizeof(v->pct[i]), "%u%%", pct <= 100 ? pct : 100);
    }
    if (v->reported) dash_fmt_uptime(s->uptime_s, dash_i18n_get(), v->uptime, sizeof(v->uptime));
    else snprintf(v->uptime, sizeof(v->uptime), "--");
    if (s->quota_gb) {
        snprintf(v->quota, sizeof(v->quota), "%.1f / %" PRIu32 " GB", (double)s->month_mb/1024, s->quota_gb);
        uint64_t percent = (uint64_t)s->month_mb*100/((uint64_t)s->quota_gb*1024);
        v->traffic = percent >= 100 ? 100 : (uint8_t)percent;
        v->traffic_color = percent >= 90 ? T_BAD : percent >= 75 ? T_WARN : T_GOOD;
        fit(v->quota, 110, &lv_font_montserrat_12);
    }
    if (s->aws_reported_at) {
        char ago[24];
        dash_fmt_ago(proxy.now-s->aws_reported_at, dash_i18n_get(), ago, sizeof(ago));
        snprintf(v->age, sizeof(v->age), dash_tr(S_PROXY_REPORT_FMT), ago);
    } else {
        snprintf(v->age, sizeof(v->age), "%s", dash_tr(S_PROXY_NO_REPORT));
    }
    fit(v->age, 86, small());
    snprintf(v->expected, sizeof(v->expected), "%s %s", dash_tr(S_PROXY_EXPECTED_IP),
             s->expected_ip[0] ? s->expected_ip : "--");
    fit(v->expected, 118, small());
}

static bool before(const dash_proxy_transit_t *a, const dash_proxy_transit_t *b)
{
    if (a->ok != b->ok) return a->ok;
    return a->ok && a->rtt_ms < b->rtt_ms;
}

static void transit_view(presentation_t *v, const dash_proxy_t *s)
{
    int order[DASH_PROXY_MAX_TRANSITS], up = 0;
    for (int i = 0; i < s->transit_count; ++i) {
        int pos = i;
        while (pos && before(&s->transits[i], &s->transits[order[pos-1]])) {
            order[pos] = order[pos-1];
            --pos;
        }
        order[pos] = i;
        if (s->transits[i].ok) ++up;
    }
    snprintf(v->transit_up, sizeof(v->transit_up), dash_tr(S_PROXY_TRANSIT_UP_FMT), up, s->transit_count);
    v->transit_count = s->transit_count < TRANSIT_ROWS ? s->transit_count : TRANSIT_ROWS;
    for (int i = 0; i < v->transit_count; ++i) {
        const dash_proxy_transit_t *t = &s->transits[order[i]];
        transit_row_t *r = &v->transits[i];
        snprintf(r->name, sizeof(r->name), "%s", t->name);
        snprintf(r->region, sizeof(r->region), "[%s]", t->region);
        fit(r->region, 30, &lv_font_montserrat_12);
        r->color = !s->probe_at ? T_GREY : t->ok ? T_GOOD : T_BAD;
        if (t->ok || !s->probe_at) delay_text(r->delay, sizeof(r->delay), t->rtt_ms);
        else snprintf(r->delay, sizeof(r->delay), "%s", dash_tr(S_PROXY_TRANSIT_TO));
        fit(r->name, 129-text_width(r->delay, &dash_font_zh12), &dash_font_zh16);
        if (s->probe_at) snprintf(r->rate, sizeof(r->rate), "%u%%", (unsigned)t->ok_pct);
        else snprintf(r->rate, sizeof(r->rate), "--");
    }
}

static void render(void)
{
    if (!proxy.panel) return;
    const dash_proxy_t *s = proxy.data;
    presentation_t next;
    memset(&next, 0, sizeof(next));
    next.tab = proxy.tab;
    next.status_color = T_LINE;
    dash_proxy_status_t status = s ? dash_proxy_status(s, proxy.now) : DASH_PROXY_WAIT;
    switch (status) {
    case DASH_PROXY_LIVE:
        next.status = S_PROXY_ST_OK;
        next.status_color = 0x2E6B45;
        if (s->health == DASH_PROXY_HEALTH_FAIL) {
            next.status = S_PROXY_ST_FAIL;
            next.status_color = 0x7A2727;
        } else if (s->health == DASH_PROXY_HEALTH_WARN) {
            next.status = S_PROXY_ST_WARN;
            next.status_color = 0x6E551B;
        }
        break;
    case DASH_PROXY_STALE: next.status = S_PROXY_ST_STALE; break;
    case DASH_PROXY_ERROR: next.status = S_PROXY_ST_ERROR; break;
    case DASH_PROXY_DISABLED: next.status = S_PROXY_ST_DISABLED; break;
    case DASH_PROXY_WAIT: next.status = S_PROXY_ST_WAIT; break;
    }
    next.details = s && s->configured && (s->probe_at || s->aws_ever_reported);
    if (next.details) {
        next.reported = s->aws_ever_reported;
        next.offline = s->aws_ever_reported && !s->aws_online;
        char rx[12], tx[12];
        bitrate(rx, s->rx_bps);
        bitrate(tx, s->tx_bps);
        snprintf(next.rates, sizeof(next.rates), dash_tr(S_PROXY_RATES_FMT), tx, rx);
        fit(next.rates, 101, small());
        topology_view(&next, s);
        switch (next.tab) {
        case 0: chain_view(&next, s); break;
        case 1: aws_view(&next, s); break;
        case 2: transit_view(&next, s); break;
        }
    }
    if (memcmp(&proxy.view, &next, sizeof(next))) {
        proxy.view = next;
        for (int i = 0; i < TABS; ++i) lv_obj_set_clickable(proxy.hit[i], next.details);
        lv_obj_invalidate(proxy.panel);
    }
}

static void select_tab(lv_event_t *e)
{
    dash_proxy_ui_set_tab((int)(intptr_t)lv_event_get_user_data(e));
}

void dash_proxy_ui_create(lv_obj_t *tile)
{
    proxy.panel = lv_obj_create(tile);
    lv_obj_remove_style_all(proxy.panel);
    lv_obj_set_pos(proxy.panel, 0, 0);
    lv_obj_set_size(proxy.panel, 240, 282);
    lv_obj_set_clickable(proxy.panel, false);
    lv_obj_set_scrollable(proxy.panel, false);
    lv_obj_add_event_cb(proxy.panel, draw, LV_EVENT_DRAW_MAIN, NULL);
    for (int i = 0; i < TABS; ++i) {
        lv_obj_t *hit = lv_obj_create(tile);
        proxy.hit[i] = hit;
        lv_obj_remove_style_all(hit);
        lv_obj_set_pos(hit, 10+i*75, TAB_Y);
        lv_obj_set_size(hit, 70, 24);
        lv_obj_set_scrollable(hit, false);
        lv_obj_set_clickable(hit, false);
        lv_obj_add_event_cb(hit, select_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    render();
}

void dash_proxy_ui_destroy(void)
{
    int tab = proxy.tab;
    memset(&proxy, 0, sizeof(proxy));
    proxy.tab = tab;
}

void dash_proxy_ui_update(const dash_proxy_t *st, int64_t now)
{
    proxy.data = st;
    proxy.now = now;
    render();
}

void dash_proxy_ui_step(int delta)
{
    dash_proxy_ui_set_tab((proxy.tab+delta%TABS+TABS)%TABS);
}

void dash_proxy_ui_set_tab(int tab)
{
    if (tab < 0 || tab >= TABS) return;
    proxy.tab = tab;
    render();
}

int dash_proxy_ui_get_tab(void)
{
    return proxy.tab;
}
