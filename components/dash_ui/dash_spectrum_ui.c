#include "dash_spectrum_ui.h"

#include <stdio.h>
#include <string.h>

#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_theme.h"
#include "dash_tools_ui.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh20)

#define CRT_BG 0x050E07
#define CRT_EDGE 0x244E2E
#define CRT_GRID 0x23502A
#define CRT_TEXT 0x8CCF98
#define PHOSPHOR 0x39FF6A

enum { PLOT_W = 212, PLOT_H = 200, PLOT_X = 3, PLOT_Y = 8, TRACE_H = 64, FALL_Y = 76, ROW_H = 2 };

static struct {
    lv_obj_t *pane, *status, *summary, *scan, *selection;
    dash_pix_t plot;
    dash_spectrum_t last;
    bool have_previous;
    uint8_t previous[DASH_SPEC_BINS];
    int channel;
} view;

static lv_obj_t *block(lv_obj_t *parent, int x, int y, int w, int h, uint32_t rgb, int radius)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(rgb), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, int width, const lv_font_t *font,
                       uint32_t rgb, lv_text_align_t align, const char *text)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, width, lv_font_get_line_height(font));
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(rgb), 0);
    lv_obj_set_style_text_align(obj, align, 0);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_MODE_CLIP);
    lv_label_set_text(obj, text);
    return obj;
}

static void set_label(lv_obj_t *obj, const char *text)
{
    if (strcmp(lv_label_get_text(obj), text)) lv_label_set_text(obj, text);
}

static int channel_bin(int ch)
{
    return DASH_SPEC_CH1_BIN + (ch - 1) * DASH_SPEC_CH_STEP;
}

static int bin_x(int bin)
{
    return dash_spectrum_bin_x(bin, PLOT_W);
}

static int level_at_x(const uint8_t level[DASH_SPEC_BINS], int x)
{
    int position = x * (DASH_SPEC_BINS - 1);
    int bin = position / (PLOT_W - 1), fraction = position % (PLOT_W - 1);
    if (!fraction) return level[bin];
    return (level[bin] * (PLOT_W - 1 - fraction) + level[bin + 1] * fraction + (PLOT_W - 1) / 2) /
           (PLOT_W - 1);
}

static int trace_y(int level)
{
    return ((255 - level) * (TRACE_H - 1) + 127) / 255;
}

static uint32_t scanline(uint32_t rgb, int y)
{
    if (y % 2 == 0) return dash_argb(rgb);
    unsigned r = (rgb >> 16) * 78 / 100;
    unsigned g = ((rgb >> 8) & 255) * 78 / 100;
    unsigned b = (rgb & 255) * 78 / 100;
    return dash_argb((r << 16) | (g << 8) | b);
}

static uint32_t phosphor(int level)
{
    static const uint8_t stops[][3] = {
        {0x00, 0x00, 0x00}, {0x0B, 0x3D, 0x1A}, {0x1F, 0x8F, 0x3A}, {0x39, 0xFF, 0x6A}, {0xC8, 0xFF, 0xD8},
    };
    int section = level / 64, offset = level % 64;
    uint32_t rgb = 0;
    for (int c = 0; c < 3; ++c) {
        int a = stops[section][c], b = stops[section + 1][c];
        rgb = (rgb << 8) | (uint32_t)((a * (63 - offset) + b * offset) / 63);
    }
    return rgb;
}

static void waterfall_row(void)
{
    uint32_t *top = view.plot.px + PLOT_W * FALL_Y;
    memmove(top + ROW_H * PLOT_W, top, (PLOT_H - FALL_Y - ROW_H) * PLOT_W * sizeof(*top));
    for (int x = 0; x < PLOT_W; ++x) {
        uint32_t rgb = phosphor(level_at_x(view.last.level, x));
        top[x] = scanline(rgb, 0);
        top[PLOT_W + x] = scanline(rgb, 1);
    }
}

static void draw_trace_line(const uint8_t level[DASH_SPEC_BINS], uint32_t core, uint32_t glow)
{
    int prev_y = trace_y(level[0]);
    for (int x = 0; x < PLOT_W; ++x) {
        int y = trace_y(level_at_x(level, x));
        int top = LV_MIN(prev_y, y), bottom = LV_MAX(prev_y, y);
        if (glow && top > 0) view.plot.px[(top - 1) * PLOT_W + x] = scanline(glow, top - 1);
        if (glow && bottom + 1 < TRACE_H) view.plot.px[(bottom + 1) * PLOT_W + x] = scanline(glow, bottom + 1);
        for (int yy = top; yy <= bottom; ++yy) view.plot.px[yy * PLOT_W + x] = scanline(core, yy);
        prev_y = y;
    }
}

static void draw_trace(void)
{
    for (int x = 0; x < PLOT_W; ++x) {
        int line = view.last.valid ? trace_y(level_at_x(view.last.level, x)) : TRACE_H;
        for (int y = 0; y < TRACE_H; ++y) {
            view.plot.px[y * PLOT_W + x] = scanline(y >= line ? 0x0D2B16 : CRT_BG, y);
        }
    }
    for (int ch = 1; ch <= 11; ch += 5) {
        int x = bin_x(channel_bin(ch));
        for (int y = 0; y < TRACE_H; y += 4) dash_pix_rect(&view.plot, x, y, 1, 2, dash_argb(CRT_GRID));
    }
    static const char *const ticks[] = {"-40", "-60", "-80"};
    for (unsigned i = 0; i < sizeof(ticks) / sizeof(ticks[0]); ++i) {
        int y = (int)(10 + i * 20) * (TRACE_H - 1) / 70;
        for (int x = 22; x < PLOT_W; x += 5) dash_pix_rect(&view.plot, x, y, 2, 1, scanline(CRT_GRID, y));
    }
    if (view.have_previous) draw_trace_line(view.previous, 0x1A7534, 0);
    if (view.last.valid) draw_trace_line(view.last.level, PHOSPHOR, 0x218743);
    for (unsigned i = 0; i < sizeof(ticks) / sizeof(ticks[0]); ++i) {
        int y = (int)(10 + i * 20) * (TRACE_H - 1) / 70;
        dash_pix_text(&view.plot, ticks[i], 2, y - 3, 1, dash_argb(CRT_TEXT));
    }
}

static void draw_axis(void)
{
    dash_pix_rect(&view.plot, 0, TRACE_H, PLOT_W, FALL_Y - TRACE_H, dash_argb(CRT_BG));
    dash_pix_rect(&view.plot, 0, TRACE_H, PLOT_W, 1, dash_argb(CRT_EDGE));
    for (int ch = 1; ch <= DASH_SPEC_CHANNELS; ch += 2) {
        char text[4];
        snprintf(text, sizeof(text), "%d", ch);
        int x = bin_x(channel_bin(ch)) - dash_pix_text_width(text, 1) / 2;
        dash_pix_text(&view.plot, text, x, FALL_Y - 7, 1, dash_argb(CRT_TEXT));
    }
    if (view.last.home_ch) {
        int x = bin_x(channel_bin(view.last.home_ch));
        for (int y = 0; y < 4; ++y) dash_pix_rect(&view.plot, x - y, TRACE_H + 1 + y, 2 * y + 1, 1, dash_argb(PHOSPHOR));
    }
}

static void update_summary(void)
{
    if (!view.plot.px) return;
    const dash_spectrum_t *s = &view.last;
    unsigned ch = (unsigned)view.channel;
    char text[112];
    if (!s->valid) {
        set_label(view.summary, s->sweep_ch ? dash_tr(S_SPEC_WAIT) : "");
        return;
    }
    if (ch && s->ap_count[ch]) {
        int peak = s->peak_rssi[ch];
        const char *minus = dash_i18n_get() == DASH_LANG_ZH ? "−" : "-";
        snprintf(text, sizeof(text), dash_tr(S_SPEC_CHANNEL_FMT), ch, (unsigned)s->ap_count[ch],
                 peak < 0 ? minus : "", peak < 0 ? -peak : peak);
    } else if (ch) {
        snprintf(text, sizeof(text), dash_tr(S_SPEC_EMPTY_CHANNEL_FMT), ch);
    } else if (s->busiest) {
        unsigned total = 0;
        for (int c = 1; c <= DASH_SPEC_CHANNELS; ++c) total += s->ap_count[c];
        int n = snprintf(text, sizeof(text), dash_tr(S_SPEC_SUMMARY_FMT), (unsigned)s->busiest, total);
        if (s->quietest && n >= 0 && (size_t)n < sizeof(text)) {
            snprintf(text + n, sizeof(text) - n, dash_tr(S_SPEC_QUIET_FMT), (unsigned)s->quietest);
        }
    } else {
        set_label(view.summary, dash_tr(S_SPEC_EMPTY));
        return;
    }
    set_label(view.summary, text);
}

static void select_channel(int ch)
{
    if (view.channel == ch) return;
    view.channel = ch;
    int bin = channel_bin(ch);
    int left = bin_x(bin - 10), right = bin_x(bin + 10);
    lv_obj_set_pos(view.selection, PLOT_X + left, PLOT_Y);
    lv_obj_set_width(view.selection, right - left + 1);
    lv_obj_set_hidden(view.selection, false);
    update_summary();
}

static void plot_clicked(lv_event_t *event)
{
    (void)event;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t point;
    lv_area_t area;
    lv_indev_get_point(indev, &point);
    lv_obj_get_coords(view.plot.img, &area);
    select_channel(dash_spectrum_channel_at_x(point.x - area.x1, PLOT_W));
}

void dash_spectrum_ui_open(lv_obj_t *parent)
{
    if (view.pane) return;
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    const lv_font_t *small = zh ? &dash_font_zh12 : &lv_font_montserrat_12;
    view.pane = block(parent, 0, 0, lv_pct(100), lv_pct(100), T_BG, 0);
    lv_obj_set_clickable(view.pane, true);
    label(view.pane, DASH_TOOL_TITLE_X, 3, 110, zh ? &dash_font_zh20 : &lv_font_montserrat_20,
          T_TEXT, LV_TEXT_ALIGN_LEFT, dash_tr(S_SPEC_TITLE));
    view.status = label(view.pane, 145, 9, 85, small, CRT_TEXT, LV_TEXT_ALIGN_RIGHT, dash_tr(S_SPEC_PAUSED));
    block(view.pane, 12, 40, 220, 232, T_SHADOW, T_RADIUS);
    lv_obj_t *card = block(view.pane, 10, 38, 220, 232, CRT_BG, T_RADIUS);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(CRT_EDGE), 0);
    view.summary = label(card, 0, 212, PLOT_W + 2 * PLOT_X, small, CRT_TEXT, LV_TEXT_ALIGN_CENTER, "");
    if (!dash_pix_create(&view.plot, card, PLOT_W, PLOT_H)) {
        set_label(view.summary, dash_tr(S_SPEC_UNAVAILABLE));
        return;
    }
    lv_obj_set_pos(view.plot.img, PLOT_X, PLOT_Y);
    lv_obj_set_clickable(view.plot.img, true);
    lv_obj_add_event_cb(view.plot.img, plot_clicked, LV_EVENT_CLICKED, NULL);
    dash_pix_clear(&view.plot, dash_argb(0));
    draw_trace();
    draw_axis();
    dash_pix_commit(&view.plot);

    view.scan = block(card, PLOT_X, PLOT_Y, 2, TRACE_H, PHOSPHOR, 0);
    lv_obj_set_style_bg_opa(view.scan, LV_OPA_30, 0);
    lv_obj_set_hidden(view.scan, true);
    view.selection = block(card, PLOT_X, PLOT_Y, 1, PLOT_H, 0, 0);
    lv_obj_set_style_bg_opa(view.selection, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(view.selection, 1, 0);
    lv_obj_set_style_border_color(view.selection, lv_color_hex(0xA5FFBA), 0);
    lv_obj_set_style_border_opa(view.selection, LV_OPA_70, 0);
    lv_obj_set_hidden(view.selection, true);
}

void dash_spectrum_ui_update(const dash_spectrum_t *spectrum)
{
    if (!view.pane) return;
    bool new_row = spectrum->valid && (!view.last.valid || spectrum->seq != view.last.seq);
    bool new_home = spectrum->home_ch != view.last.home_ch;
    bool new_scan = spectrum->sweep_ch != view.last.sweep_ch;
    if (new_row && view.last.valid) {
        memcpy(view.previous, view.last.level, sizeof(view.previous));
        view.have_previous = true;
    }
    view.last = *spectrum;
    if (new_scan) {
        char text[32];
        if (spectrum->sweep_ch) {
            snprintf(text, sizeof(text), dash_tr(S_SPEC_SCAN_FMT), (unsigned)spectrum->sweep_ch);
            set_label(view.status, text);
        } else {
            set_label(view.status, dash_tr(S_SPEC_PAUSED));
        }
        if (view.scan) {
            if (spectrum->sweep_ch) {
                lv_obj_set_x(view.scan, PLOT_X + bin_x(channel_bin(spectrum->sweep_ch)) - 1);
            }
            lv_obj_set_hidden(view.scan, !spectrum->sweep_ch);
        }
    }
    if (!view.plot.px) return;
    if (new_row) {
        waterfall_row();
        draw_trace();
        draw_axis();
        dash_pix_commit(&view.plot);
    } else if (new_home) {
        draw_axis();
        lv_area_t axis;
        lv_obj_get_coords(view.plot.img, &axis);
        axis.y2 = axis.y1 + FALL_Y - 1;
        axis.y1 += TRACE_H;
        lv_obj_invalidate_area(view.plot.img, &axis);
    }
    if (new_row || (new_scan && !spectrum->valid)) update_summary();
}

void dash_spectrum_ui_turn(int steps)
{
    if (!view.selection || !steps) return;
    int ch = view.channel ? view.channel : view.last.home_ch ? view.last.home_ch : 1;
    int move = LV_CLAMP(-DASH_SPEC_CHANNELS, steps, DASH_SPEC_CHANNELS);
    select_channel(LV_CLAMP(1, ch + move, DASH_SPEC_CHANNELS));
}

bool dash_spectrum_ui_is_open(void)
{
    return view.pane != NULL;
}

void dash_spectrum_ui_close(void)
{
    if (!view.pane) return;
    lv_obj_delete(view.pane);
    dash_pix_destroy(&view.plot);
    memset(&view, 0, sizeof(view));
}

bool dash_spectrum_ui_back(void)
{
    if (!view.pane) return false;
    dash_spectrum_ui_close();
    return true;
}

void dash_spectrum_ui_destroy(void)
{
    dash_spectrum_ui_close();
}
