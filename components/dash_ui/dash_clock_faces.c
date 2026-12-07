#include "dash_clock_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dash_calendar.h"
#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_theme.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh16)
LV_FONT_DECLARE(dash_font_zh20)
LV_FONT_DECLARE(dash_font_clock)
LV_FONT_DECLARE(dash_font_num36)
LV_FONT_DECLARE(dash_font_num120)
LV_FONT_DECLARE(dash_font_num160)

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ shared helpers */

static bool is_zh(void)
{
    return dash_i18n_get() == DASH_LANG_ZH;
}

static const lv_font_t *body_font(void)
{
    return is_zh() ? &dash_font_zh16 : &lv_font_montserrat_16;
}

static const lv_font_t *small_font(void)
{
    return is_zh() ? &dash_font_zh12 : &lv_font_montserrat_12;
}

static lv_obj_t *rect(lv_obj_t *p, int x, int y, int w, int h, uint32_t color, int radius)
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

static lv_obj_t *make_label(lv_obj_t *p, int x, int y, int w, const lv_font_t *font, uint32_t ink, lv_text_align_t align)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(ink), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_text(l, "");
    return l;
}

static void set_lbl(lv_obj_t *l, const char *s)
{
    if (l && strcmp(lv_label_get_text(l), s) != 0) lv_label_set_text(l, s);
}

static void show(lv_obj_t *o, bool visible)
{
    if (o && lv_obj_is_hidden(o) == visible) lv_obj_set_hidden(o, !visible);
}

static void fmt_date(char *buf, size_t cap, const dash_clock_tm_t *tm)
{
    static const char *const mon_en[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
    };
    if (!tm->valid) {
        snprintf(buf, cap, "%s", dash_tr(S_CLOCK_NO_TIME));
        return;
    }
    const char *wd = dash_tr((dash_str_t)(S_WD_SUN + (tm->wday >= 0 && tm->wday < 7 ? tm->wday : 0)));
    if (is_zh()) {
        char md[24];
        snprintf(md, sizeof(md), dash_tr(S_CLOCK_DATE_ZH_FMT), tm->mon, tm->mday);
        snprintf(buf, cap, "%s %s", md, wd);
    } else {
        const char *m = (tm->mon >= 1 && tm->mon <= 12) ? mon_en[tm->mon - 1] : "---";
        snprintf(buf, cap, "%s, %s %d", wd, m, tm->mday);
    }
}

static void fmt_holiday(char *buf, size_t cap, int64_t utc, bool valid)
{
    buf[0] = '\0';
    if (!valid) return;
    uint16_t flags = dash_holidays_at(utc);
    if (!flags) return;
    size_t used = 0;
    for (int i = 0; i <= 10; ++i) {
        if (!(flags & (1u << i))) continue;
        const char *name = dash_tr((dash_str_t)(S_HOL_SPRING + i));
        int n = snprintf(buf + used, cap - used, "%s%s", used ? " / " : "", name);
        if (n <= 0 || (size_t)n >= cap - used) break;
        used += (size_t)n;
    }
}

static void pix_put(dash_pix_t *p, int x, int y, uint32_t argb)
{
    if (x >= 0 && y >= 0 && x < p->w && y < p->h) p->px[y * p->w + x] = argb;
}

static void pix_blend(dash_pix_t *p, int x, int y, uint32_t fg, int a)
{
    if (x < 0 || y < 0 || x >= p->w || y >= p->h || a <= 0) return;
    if (a >= 255) {
        p->px[y * p->w + x] = dash_argb(fg);
        return;
    }
    uint32_t bg = p->px[y * p->w + x];
    int br = (int)((bg >> 16) & 0xFF), bgc = (int)((bg >> 8) & 0xFF), bb = (int)(bg & 0xFF);
    int fr = (int)((fg >> 16) & 0xFF), fgc = (int)((fg >> 8) & 0xFF), fb = (int)(fg & 0xFF);
    int r = br + ((fr - br) * a + 127) / 255;
    int g = bgc + ((fgc - bgc) * a + 127) / 255;
    int b = bb + ((fb - bb) * a + 127) / 255;
    p->px[y * p->w + x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static void draw_aa_seg(dash_pix_t *p, float x0, float y0, float x1, float y1, float half_w, uint32_t rgb)
{
    int minx = (int)floorf((x0 < x1 ? x0 : x1) - half_w - 2.0f);
    int maxx = (int)ceilf((x0 > x1 ? x0 : x1) + half_w + 2.0f);
    int miny = (int)floorf((y0 < y1 ? y0 : y1) - half_w - 2.0f);
    int maxy = (int)ceilf((y0 > y1 ? y0 : y1) + half_w + 2.0f);
    float dx = x1 - x0, dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 < 0.001f) return;
    for (int y = miny; y <= maxy; ++y) {
        if (y < 0 || y >= p->h) continue;
        for (int x = minx; x <= maxx; ++x) {
            if (x < 0 || x >= p->w) continue;
            float t = (((float)x - x0) * dx + ((float)y - y0) * dy) / len2;
            if (t < 0.0f) t = 0.0f;
            else if (t > 1.0f) t = 1.0f;
            float px = x0 + t * dx, py = y0 + t * dy;
            float dist = sqrtf(((float)x - px) * ((float)x - px) + ((float)y - py) * ((float)y - py));
            if (dist <= half_w) {
                pix_put(p, x, y, dash_argb(rgb));
            } else if (dist < half_w + 1.2f) {
                int a = (int)((half_w + 1.2f - dist) / 1.2f * 255.0f);
                pix_blend(p, x, y, rgb, a);
            }
        }
    }
}

static void draw_aa_circle(dash_pix_t *p, float cx, float cy, float radius, uint32_t rgb)
{
    int minx = (int)floorf(cx - radius - 2.0f);
    int maxx = (int)ceilf(cx + radius + 2.0f);
    int miny = (int)floorf(cy - radius - 2.0f);
    int maxy = (int)ceilf(cy + radius + 2.0f);
    for (int y = miny; y <= maxy; ++y) {
        if (y < 0 || y >= p->h) continue;
        for (int x = minx; x <= maxx; ++x) {
            if (x < 0 || x >= p->w) continue;
            float dx = (float)x - cx, dy = (float)y - cy;
            float r = sqrtf(dx * dx + dy * dy);
            if (r <= radius - 0.5f) {
                pix_put(p, x, y, dash_argb(rgb));
            } else if (r < radius + 0.7f) {
                int a = (int)((radius + 0.7f - r) / 1.2f * 255.0f);
                pix_blend(p, x, y, rgb, a);
            }
        }
    }
}

/* ================================================================== 0. PIXEL */

static struct {
    dash_pix_t hhmm;
    dash_pix_t sec_bar;
    lv_obj_t *date_lbl;
    lv_obj_t *hol_lbl;
    int last_hm;
    int last_s;
    int last_day;
} s_pix;

static void pixel_build(lv_obj_t *parent)
{
    memset(&s_pix, 0, sizeof(s_pix));
    s_pix.last_hm = s_pix.last_s = s_pix.last_day = -2;

    rect(parent, 0, 0, DASH_UI_W, DASH_UI_H, T_BG, 0);

    /* Subtle warm pixel stars in the deep violet night sky */
    static const struct { int x, y, sz; uint32_t c; } stars[] = {
        {24, 28, 2, 0x4E4666},  {68, 46, 2, 0x3D3652},  {118, 24, 3, 0x6A5B80},
        {176, 38, 2, 0x4E4666}, {212, 26, 2, 0xFFB454}, {36, 72, 2, 0x3D3652},
        {206, 70, 2, 0x4E4666}, {18, 248, 2, 0x3D3652}, {218, 256, 2, 0x4E4666},
        {52, 278, 2, 0x3A344D}, {190, 284, 2, 0x5B4D70},
    };
    for (size_t i = 0; i < sizeof(stars) / sizeof(stars[0]); ++i) {
        rect(parent, stars[i].x, stars[i].y, stars[i].sz, stars[i].sz, stars[i].c, 0);
    }

    /* Warm accent top bar */
    rect(parent, (DASH_UI_W - 44) / 2, 66, 44, 3, T_ACCENT, 0);

    /* Big 7x pixel HH:MM (216 x 58) */
    if (dash_pix_create(&s_pix.hhmm, parent, 216, 58)) {
        lv_obj_set_pos(s_pix.hhmm.img, 12, 92);
        lv_obj_set_clickable(s_pix.hhmm.img, false);
    }

    /* 60-cell pixel second bar + 2x pixel seconds readout (216 x 24) */
    if (dash_pix_create(&s_pix.sec_bar, parent, 216, 24)) {
        lv_obj_set_pos(s_pix.sec_bar.img, 12, 170);
        lv_obj_set_clickable(s_pix.sec_bar.img, false);
    }

    /* Subtle divider */
    rect(parent, 32, 208, DASH_UI_W - 64, 2, T_LINE, 0);

    s_pix.date_lbl = make_label(parent, 12, 224, DASH_UI_W - 24, body_font(), T_TEXT, LV_TEXT_ALIGN_CENTER);
    s_pix.hol_lbl = make_label(parent, 12, 252, DASH_UI_W - 24, small_font(), T_ACCENT, LV_TEXT_ALIGN_CENTER);
}

static void pixel_draw_hhmm(const dash_clock_tm_t *tm)
{
    if (!s_pix.hhmm.px) return;
    dash_pix_clear(&s_pix.hhmm, 0);
    char hh[4], mm[4];
    if (tm->valid) {
        snprintf(hh, sizeof(hh), "%02d", tm->h);
        snprintf(mm, sizeof(mm), "%02d", tm->m);
    } else {
        snprintf(hh, sizeof(hh), "--");
        snprintf(mm, sizeof(mm), "--");
    }
    const int sc = 7;
    int tw = dash_pix_text_width("00:00", sc);
    int x0 = (s_pix.hhmm.w - tw) / 2;
    int y0 = 3;
    int x = x0;
    /* Pixel drop shadow */
    dash_pix_text(&s_pix.hhmm, hh, x + 3, y0 + 3, sc, dash_argb(T_SHADOW));
    x += dash_pix_text(&s_pix.hhmm, hh, x, y0, sc, dash_argb(T_TEXT));
    dash_pix_text(&s_pix.hhmm, ":", x + 3, y0 + 3, sc, dash_argb(T_SHADOW));
    x += dash_pix_text(&s_pix.hhmm, ":", x, y0, sc, dash_argb(T_ACCENT));
    dash_pix_text(&s_pix.hhmm, mm, x + 3, y0 + 3, sc, dash_argb(T_SHADOW));
    dash_pix_text(&s_pix.hhmm, mm, x, y0, sc, dash_argb(T_TEXT));
    dash_pix_commit(&s_pix.hhmm);
}

static void pixel_draw_sec(const dash_clock_tm_t *tm)
{
    if (!s_pix.sec_bar.px) return;
    dash_pix_clear(&s_pix.sec_bar, 0);
    /* 60 ticks: 2px wide + 1px gap = 180px (x = 4..183) */
    for (int i = 0; i < 60; ++i) {
        bool major = (i % 5) == 0;
        int h = major ? 10 : 7;
        int y = 14 - h;
        uint32_t c = T_LINE;
        if (tm->valid) {
            if (i < tm->s) c = T_ACCENT;
            else if (i == tm->s) c = T_TEXT;
        }
        dash_pix_rect(&s_pix.sec_bar, 4 + i * 3, y, 2, h, dash_argb(c));
    }
    char sb[4];
    if (tm->valid) snprintf(sb, sizeof(sb), "%02d", tm->s);
    else snprintf(sb, sizeof(sb), "--");
    dash_pix_text(&s_pix.sec_bar, sb, 191, 4, 2, dash_argb(tm->valid ? T_MUTED : T_GREY));
    dash_pix_commit(&s_pix.sec_bar);
}

static void pixel_update(const dash_clock_tm_t *tm, const dash_clock_env_t *env, bool force)
{
    int hm = tm->valid ? tm->h * 60 + tm->m : -1;
    int sec = tm->valid ? tm->s : -1;
    int day = tm->valid ? tm->year * 400 + tm->mon * 32 + tm->mday : -1;

    if (force || hm != s_pix.last_hm) {
        s_pix.last_hm = hm;
        pixel_draw_hhmm(tm);
    }
    if (force || sec != s_pix.last_s) {
        s_pix.last_s = sec;
        pixel_draw_sec(tm);
    }
    if (force || day != s_pix.last_day) {
        s_pix.last_day = day;
        char buf[64];
        fmt_date(buf, sizeof(buf), tm);
        set_lbl(s_pix.date_lbl, buf);
        fmt_holiday(buf, sizeof(buf), env->utc, tm->valid);
        set_lbl(s_pix.hol_lbl, buf);
    }
}

static void pixel_free(void)
{
    dash_pix_destroy(&s_pix.hhmm);
    dash_pix_destroy(&s_pix.sec_bar);
    memset(&s_pix, 0, sizeof(s_pix));
}

/* ================================================================== 1. FLIP */

#define FLIP_W 188
#define FLIP_H 122
#define FLIP_HALF 61
#define FLIP_X ((DASH_UI_W - FLIP_W) / 2)
#define FLIP_NUM_Y 15 /* (122 - 93) / 2 */
#define FLIP_TOP_BG 0x221F2D
#define FLIP_BOT_BG 0x1A1724

typedef struct {
    lv_obj_t *box;
    lv_obj_t *lbl_cur;
    lv_obj_t *old_bot;
    lv_obj_t *lbl_old_bot;
    lv_obj_t *flap_top;
    lv_obj_t *lbl_old_top;
    lv_obj_t *flap_bot;
    lv_obj_t *lbl_new_bot;
    char cur[4];
} flip_card_t;

static struct {
    flip_card_t card[2]; /* 0 = hour, 1 = minute */
    lv_obj_t *date_lbl;
    int last_h, last_m, last_day;
    bool anim_ready;
} s_flip;

static void flip_anim_exec(void *var, int32_t v)
{
    flip_card_t *c = (flip_card_t *)var;
    if (!c->flap_top || !c->flap_bot) return;
    if (v <= FLIP_HALF) {
        int h = FLIP_HALF - (int)v;
        show(c->flap_top, h > 0);
        show(c->flap_bot, false);
        if (h > 0) {
            lv_obj_set_y(c->flap_top, (int)v);
            lv_obj_set_height(c->flap_top, h);
            lv_obj_set_y(c->lbl_old_top, FLIP_NUM_Y - (int)v / 2);
        }
    } else {
        int p = (int)v - FLIP_HALF;
        show(c->flap_top, false);
        show(c->flap_bot, p > 0);
        if (p > 0) {
            lv_obj_set_height(c->flap_bot, p);
            lv_obj_set_y(c->lbl_new_bot, (FLIP_NUM_Y - FLIP_HALF) - (FLIP_HALF - p) / 2);
        }
    }
}

static void flip_anim_done(lv_anim_t *a)
{
    flip_card_t *c = (flip_card_t *)a->var;
    show(c->old_bot, false);
    show(c->flap_top, false);
    show(c->flap_bot, false);
}

static void flip_card_create(lv_obj_t *parent, flip_card_t *c, int y)
{
    /* Drop shadow behind card */
    rect(parent, FLIP_X + 2, y + 4, FLIP_W, FLIP_H, 0x060509, 14);

    lv_obj_t *box = c->box = rect(parent, FLIP_X, y, FLIP_W, FLIP_H, FLIP_BOT_BG, 14);
    lv_obj_set_style_clip_corner(box, true, 0);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(0x322D42), 0);

    /* Subtle two-tone upper/lower face for depth */
    rect(box, 0, 0, FLIP_W, FLIP_HALF, FLIP_TOP_BG, 0);

    c->lbl_cur = make_label(box, 0, FLIP_NUM_Y, FLIP_W, &dash_font_num120, T_TEXT, LV_TEXT_ALIGN_CENTER);

    /* Overlay layers used only during the 260 ms mechanical flip */
    c->old_bot = rect(box, 0, FLIP_HALF, FLIP_W, FLIP_HALF, FLIP_BOT_BG, 0);
    c->lbl_old_bot = make_label(c->old_bot, 0, FLIP_NUM_Y - FLIP_HALF, FLIP_W, &dash_font_num120, T_TEXT, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_hidden(c->old_bot, true);

    c->flap_top = rect(box, 0, 0, FLIP_W, FLIP_HALF, 0x262333, 0);
    c->lbl_old_top = make_label(c->flap_top, 0, FLIP_NUM_Y, FLIP_W, &dash_font_num120, T_TEXT, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_hidden(c->flap_top, true);

    c->flap_bot = rect(box, 0, FLIP_HALF, FLIP_W, 0, FLIP_BOT_BG, 0);
    c->lbl_new_bot = make_label(c->flap_bot, 0, FLIP_NUM_Y - FLIP_HALF, FLIP_W, &dash_font_num120, T_TEXT, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_hidden(c->flap_bot, true);

    /* Center split seam & left/right hinges on top */
    rect(box, 0, FLIP_HALF - 1, FLIP_W, 2, 0x09080E, 0);
    rect(box, 3, FLIP_HALF - 7, 5, 14, 0x3D374E, 2);
    rect(box, FLIP_W - 8, FLIP_HALF - 7, 5, 14, 0x3D374E, 2);
}

static void flip_card_set(flip_card_t *c, const char *txt, bool animate)
{
    if (!c->box) return;
    if (strcmp(c->cur, txt) == 0) return;
    char prev[4];
    snprintf(prev, sizeof(prev), "%.3s", c->cur);
    snprintf(c->cur, sizeof(c->cur), "%.3s", txt);

    lv_anim_delete(c, NULL);
    set_lbl(c->lbl_cur, c->cur);
    if (!animate || !prev[0]) {
        show(c->old_bot, false);
        show(c->flap_top, false);
        show(c->flap_bot, false);
        return;
    }
    set_lbl(c->lbl_old_top, prev);
    set_lbl(c->lbl_old_bot, prev);
    set_lbl(c->lbl_new_bot, c->cur);
    show(c->old_bot, true);
    show(c->flap_top, true);
    show(c->flap_bot, false);
    lv_obj_set_y(c->flap_top, 0);
    lv_obj_set_height(c->flap_top, FLIP_HALF);
    lv_obj_set_y(c->lbl_old_top, FLIP_NUM_Y);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, c);
    lv_anim_set_exec_cb(&a, flip_anim_exec);
    lv_anim_set_values(&a, 0, FLIP_H);
    lv_anim_set_duration(&a, 260);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_completed_cb(&a, flip_anim_done);
    lv_anim_start(&a);
}

static void flip_build(lv_obj_t *parent)
{
    memset(&s_flip, 0, sizeof(s_flip));
    s_flip.last_h = s_flip.last_m = s_flip.last_day = -2;

    rect(parent, 0, 0, DASH_UI_W, DASH_UI_H, 0x0D0C12, 0);
    flip_card_create(parent, &s_flip.card[0], 18);
    flip_card_create(parent, &s_flip.card[1], 150);

    const lv_font_t *sf = small_font();
    s_flip.date_lbl = make_label(parent, 12, 286, DASH_UI_W - 24, sf, T_MUTED, LV_TEXT_ALIGN_CENTER);
}

static void flip_update(const dash_clock_tm_t *tm, const dash_clock_env_t *env, bool force)
{
    (void)env;
    int h = tm->valid ? tm->h : -1;
    int m = tm->valid ? tm->m : -1;
    int day = tm->valid ? tm->year * 400 + tm->mon * 32 + tm->mday : -1;
    bool anim = !force && s_flip.anim_ready;

    if (force || h != s_flip.last_h) {
        s_flip.last_h = h;
        char b[4];
        if (tm->valid) snprintf(b, sizeof(b), "%02d", h);
        else snprintf(b, sizeof(b), "--");
        flip_card_set(&s_flip.card[0], b, anim);
    }
    if (force || m != s_flip.last_m) {
        s_flip.last_m = m;
        char b[4];
        if (tm->valid) snprintf(b, sizeof(b), "%02d", m);
        else snprintf(b, sizeof(b), "--");
        flip_card_set(&s_flip.card[1], b, anim);
    }
    if (force || day != s_flip.last_day) {
        s_flip.last_day = day;
        char b[48];
        if (tm->valid) {
            const char *wd = dash_tr((dash_str_t)(S_WD_SUN + (tm->wday >= 0 && tm->wday < 7 ? tm->wday : 0)));
            snprintf(b, sizeof(b), "%s  %02d/%02d", wd, tm->mon, tm->mday);
        } else {
            snprintf(b, sizeof(b), "%s", dash_tr(S_CLOCK_NO_TIME));
        }
        set_lbl(s_flip.date_lbl, b);
    }
    s_flip.anim_ready = true;
}

static void flip_free(void)
{
    lv_anim_delete(&s_flip.card[0], NULL);
    lv_anim_delete(&s_flip.card[1], NULL);
    memset(&s_flip, 0, sizeof(s_flip));
}

/* ================================================================== 2. RECT (Minimal Black Rectangular Analog) */

#define RECT_CX (DASH_UI_W / 2)
#define RECT_CY (DASH_UI_H / 2)
#define RECT_TICK_COL 0x8E8E98

static struct {
    dash_pix_t bg;
    lv_obj_t *time_lbl, *date_lbl;
    lv_obj_t *h_neck, *h_pill, *m_neck, *m_pill, *s_hand, *hub;
    lv_point_precise_t h_npts[2], h_ppts[2], m_npts[2], m_ppts[2], s_pts[2];
    int last_hm, last_s, last_day;
} s_rect;

static void rect_draw_radial(dash_pix_t *p, float deg, float r0, float r1)
{
    float rad = (deg - 90.0f) * (float)(M_PI / 180.0);
    float c = cosf(rad), s = sinf(rad);
    draw_aa_seg(p, RECT_CX + c * r0, RECT_CY + s * r0,
                RECT_CX + c * r1, RECT_CY + s * r1, 1.15f, RECT_TICK_COL);
}

static void rect_draw_bg(void)
{
    dash_pix_t *p = &s_rect.bg;
    if (!p->px) return;
    dash_pix_clear(p, dash_argb(0x000000));

    /* Bold edge numerals (12, 2, 3, 4, 6, 8, 9, 10) hugging the 240x320 screen edges */
    const lv_font_t *nf = &dash_font_num36;
    const int lh = nf->line_height; /* 28 */
    const int pad = 10;
    const uint32_t white = 0xFFFFFF;

    int w12 = dash_pix_font_width(nf, "12");
    int w6 = dash_pix_font_width(nf, "6");
    int w2 = dash_pix_font_width(nf, "2");
    int w3 = dash_pix_font_width(nf, "3");
    int w4 = dash_pix_font_width(nf, "4");
    dash_pix_font_text(p, nf, "12", RECT_CX - w12 / 2, 14, white, 255);
    dash_pix_font_text(p, nf, "6",  RECT_CX - w6 / 2, DASH_UI_H - 14 - lh, white, 255);
    dash_pix_font_text(p, nf, "9",  pad, RECT_CY - lh / 2, white, 255);
    dash_pix_font_text(p, nf, "3",  DASH_UI_W - pad - w3, RECT_CY - lh / 2, white, 255);
    dash_pix_font_text(p, nf, "10", pad, 74, white, 255);
    dash_pix_font_text(p, nf, "2",  DASH_UI_W - pad - w2, 74, white, 255);
    dash_pix_font_text(p, nf, "8",  pad, DASH_UI_H - 74 - lh, white, 255);
    dash_pix_font_text(p, nf, "4",  DASH_UI_W - pad - w4, DASH_UI_H - 74 - lh, white, 255);

    /* Radial ticks pointing to center (120, 160):
     * long slashes at 1, 5, 7, 11; inner accent ticks beside 2, 4, 8, 10; horizontal bars at 3 & 9. */
    rect_draw_radial(p, 30.0f,  112.0f, 146.0f); /* 1 */
    rect_draw_radial(p, 150.0f, 112.0f, 146.0f); /* 5 */
    rect_draw_radial(p, 210.0f, 112.0f, 146.0f); /* 7 */
    rect_draw_radial(p, 330.0f, 112.0f, 146.0f); /* 11 */

    rect_draw_radial(p, 60.0f,  74.0f, 92.0f);   /* 2 */
    rect_draw_radial(p, 120.0f, 74.0f, 92.0f);   /* 4 */
    rect_draw_radial(p, 240.0f, 74.0f, 92.0f);   /* 8 */
    rect_draw_radial(p, 300.0f, 74.0f, 92.0f);   /* 10 */

    draw_aa_seg(p, 42.0f, (float)RECT_CY, 64.0f, (float)RECT_CY, 1.0f, RECT_TICK_COL);   /* 9 */
    draw_aa_seg(p, 176.0f, (float)RECT_CY, 198.0f, (float)RECT_CY, 1.0f, RECT_TICK_COL); /* 3 */

    dash_pix_commit(p);
}

static lv_obj_t *make_rect_hand(lv_obj_t *parent, int width, uint32_t color)
{
    lv_obj_t *l = lv_line_create(parent);
    lv_obj_set_pos(l, 0, 0);
    lv_obj_set_style_line_width(l, width, 0);
    lv_obj_set_style_line_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_line_rounded(l, true, 0);
    lv_obj_set_clickable(l, false);
    return l;
}

static void set_rect_seg(lv_obj_t *line, lv_point_precise_t pts[2], float deg, float r0, float r1)
{
    float rad = (deg - 90.0f) * (float)(M_PI / 180.0);
    float c = cosf(rad), s = sinf(rad);
    pts[0].x = (lv_value_precise_t)lroundf(RECT_CX + c * r0);
    pts[0].y = (lv_value_precise_t)lroundf(RECT_CY + s * r0);
    pts[1].x = (lv_value_precise_t)lroundf(RECT_CX + c * r1);
    pts[1].y = (lv_value_precise_t)lroundf(RECT_CY + s * r1);
    lv_line_set_points(line, pts, 2);
}

static void rect_build(lv_obj_t *parent)
{
    memset(&s_rect, 0, sizeof(s_rect));
    s_rect.last_hm = s_rect.last_s = s_rect.last_day = -2;

    rect(parent, 0, 0, DASH_UI_W, DASH_UI_H, 0x000000, 0);
    if (dash_pix_create(&s_rect.bg, parent, DASH_UI_W, DASH_UI_H)) {
        lv_obj_set_pos(s_rect.bg.img, 0, 0);
        lv_obj_set_clickable(s_rect.bg.img, false);
        rect_draw_bg();
    }

    /* Embedded digital time (HH:MM:SS) above center and weekday+day below center */
    s_rect.time_lbl = make_label(parent, 56, 94, 128, &lv_font_montserrat_14, 0xF2F2F7, LV_TEXT_ALIGN_CENTER);
    const lv_font_t *df = is_zh() ? &dash_font_zh16 : &lv_font_montserrat_14;
    s_rect.date_lbl = make_label(parent, 56, 212, 128, df, 0xF2F2F7, LV_TEXT_ALIGN_CENTER);

    /* Signature StandBy pill hands (thin stem + bold rounded white bar) + slender second hand */
    s_rect.h_neck = make_rect_hand(parent, 3, 0xE5E5EA);
    s_rect.h_pill = make_rect_hand(parent, 8, 0xFFFFFF);
    s_rect.m_neck = make_rect_hand(parent, 3, 0xE5E5EA);
    s_rect.m_pill = make_rect_hand(parent, 6, 0xFFFFFF);
    s_rect.s_hand = make_rect_hand(parent, 2, 0xD2D2DC);

    /* Hollow white center ring */
    s_rect.hub = rect(parent, RECT_CX - 5, RECT_CY - 5, 10, 10, 0x000000, 5);
    lv_obj_set_style_border_width(s_rect.hub, 2, 0);
    lv_obj_set_style_border_color(s_rect.hub, lv_color_hex(0xFFFFFF), 0);
}

static void rect_update(const dash_clock_tm_t *tm, const dash_clock_env_t *env, bool force)
{
    (void)env;
    int hm = tm->valid ? tm->h * 60 + tm->m : -1;
    int sec = tm->valid ? tm->s : -1;
    int day = tm->valid ? tm->year * 400 + tm->mon * 32 + tm->mday : -1;

    show(s_rect.h_neck, tm->valid);
    show(s_rect.h_pill, tm->valid);
    show(s_rect.m_neck, tm->valid);
    show(s_rect.m_pill, tm->valid);
    show(s_rect.s_hand, tm->valid);

    if (force || hm != s_rect.last_hm) {
        s_rect.last_hm = hm;
        if (tm->valid) {
            float h_deg = (float)(tm->h % 12) * 30.0f + (float)tm->m * 0.5f;
            float m_deg = (float)tm->m * 6.0f;
            set_rect_seg(s_rect.h_neck, s_rect.h_npts, h_deg, 4.0f, 15.0f);
            set_rect_seg(s_rect.h_pill, s_rect.h_ppts, h_deg, 14.0f, 56.0f);
            set_rect_seg(s_rect.m_neck, s_rect.m_npts, m_deg, 4.0f, 15.0f);
            set_rect_seg(s_rect.m_pill, s_rect.m_ppts, m_deg, 14.0f, 84.0f);
        }
    }
    if (force || sec != s_rect.last_s) {
        s_rect.last_s = sec;
        char tb[16];
        if (tm->valid) {
            set_rect_seg(s_rect.s_hand, s_rect.s_pts, (float)tm->s * 6.0f, -20.0f, 96.0f);
            snprintf(tb, sizeof(tb), "%02d:%02d:%02d", tm->h, tm->m, tm->s);
        } else {
            snprintf(tb, sizeof(tb), "--:--:--");
        }
        set_lbl(s_rect.time_lbl, tb);
    }
    if (force || day != s_rect.last_day) {
        s_rect.last_day = day;
        char db[48];
        if (tm->valid) {
            static const char *const wd_up[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
            int wd = (tm->wday >= 0 && tm->wday < 7) ? tm->wday : 0;
            if (is_zh()) snprintf(db, sizeof(db), "%s %d", dash_tr((dash_str_t)(S_WD_SUN + wd)), tm->mday);
            else snprintf(db, sizeof(db), "%s %d", wd_up[wd], tm->mday);
        } else {
            snprintf(db, sizeof(db), "%s", dash_tr(S_CLOCK_NO_TIME));
        }
        set_lbl(s_rect.date_lbl, db);
    }
}

static void rect_free(void)
{
    dash_pix_destroy(&s_rect.bg);
    memset(&s_rect, 0, sizeof(s_rect));
}

/* ================================================================== 3. BIG */

static struct {
    lv_obj_t *hour_lbl;
    lv_obj_t *min_lbl;
    lv_obj_t *info_lbl;
    int last_hm;
    int last_info_key;
} s_big;

static void big_build(lv_obj_t *parent)
{
    memset(&s_big, 0, sizeof(s_big));
    s_big.last_hm = s_big.last_info_key = -2;

    rect(parent, 0, 0, DASH_UI_W, DASH_UI_H, 0x08070C, 0);
    /* Giant stacked StandBy typography: 93px line height each */
    s_big.hour_lbl = make_label(parent, 0, 32, DASH_UI_W, &dash_font_num120, T_TEXT, LV_TEXT_ALIGN_CENTER);
    s_big.min_lbl = make_label(parent, 0, 134, DASH_UI_W, &dash_font_num120, T_ACCENT, LV_TEXT_ALIGN_CENTER);
    rect(parent, (DASH_UI_W - 60) / 2, 246, 60, 2, 0x262234, 0);
    s_big.info_lbl = make_label(parent, 10, 264, DASH_UI_W - 20, small_font(), T_MUTED, LV_TEXT_ALIGN_CENTER);
}

static void big_update(const dash_clock_tm_t *tm, const dash_clock_env_t *env, bool force)
{
    int hm = tm->valid ? tm->h * 60 + tm->m : -1;
    if (force || hm != s_big.last_hm) {
        s_big.last_hm = hm;
        char hb[4], mb[4];
        if (tm->valid) {
            snprintf(hb, sizeof(hb), "%02d", tm->h);
            snprintf(mb, sizeof(mb), "%02d", tm->m);
        } else {
            snprintf(hb, sizeof(hb), "--");
            snprintf(mb, sizeof(mb), "--");
        }
        set_lbl(s_big.hour_lbl, hb);
        set_lbl(s_big.min_lbl, mb);
    }

    int t10 = env->sensor_valid ? (int)lroundf(env->temp_c * 10.0f) : 0;
    int hum = env->sensor_valid ? (int)lroundf(env->humidity) : 0;
    int day = tm->valid ? tm->mon * 32 + tm->mday : -1;
    int key = (day << 16) ^ (env->sensor_valid ? (1 << 15) ^ (t10 << 7) ^ hum : 0);
    if (force || key != s_big.last_info_key) {
        s_big.last_info_key = key;
        char date[48], buf[80];
        fmt_date(date, sizeof(date), tm);
        if (tm->valid && env->sensor_valid) {
            /* Montserrat lacks middle dot; use '|' in English, '·' in Chinese */
            const char *sep = is_zh() ? " · " : " | ";
            snprintf(buf, sizeof(buf), "%s%s%.1f°C %d%%", date, sep, (double)env->temp_c, hum);
        } else {
            snprintf(buf, sizeof(buf), "%s", date);
        }
        set_lbl(s_big.info_lbl, buf);
    }
}

static void big_free(void)
{
    memset(&s_big, 0, sizeof(s_big));
}

/* ================================================================== 4. POSTER (Klein Blue & Coral Calendar) */

#define POSTER_BG   0x0E277C
#define POSTER_PINK 0xF2687A
#define POSTER_BLUE 0x5C90FF
#define POSTER_DIM  0x3358B5
#define POSTER_W    224
#define POSTER_H    222

static struct {
    dash_pix_t cal;
    lv_obj_t *ym_lbl, *sub_lbl, *time_lbl;
    int last_hm, last_day;
} s_poster;

static void poster_draw_cal(const dash_clock_tm_t *tm)
{
    dash_pix_t *p = &s_poster.cal;
    if (!p->px) return;
    dash_pix_clear(p, dash_argb(POSTER_BG));
    if (!tm->valid) {
        dash_pix_commit(p);
        return;
    }

    /* Layer 1: Giant coral-pink day number centered behind the 6-row date grid */
    char day_s[4];
    snprintf(day_s, sizeof(day_s), "%d", tm->mday);
    const lv_font_t *gf = &dash_font_num160;
    int gw = dash_pix_font_width(gf, day_s);
    dash_pix_font_text(p, gf, day_s, (POSTER_W - gw) / 2, 50, POSTER_PINK, 255);

    /* Layer 2: 7x7 anti-aliased electric-blue monthly calendar overlaid on top */
    const int cw = 32; /* 7 * 32 = 224 */
    const int ch = 31;
    const int head_y = 6;
    const int grid_y0 = 32;
    const lv_font_t *wf = is_zh() ? &dash_font_zh16 : &lv_font_montserrat_16;
    for (int c = 0; c < 7; ++c) {
        const char *wd = dash_tr((dash_str_t)(S_CLOCK_WD1_SUN + c));
        int w = dash_pix_font_width(wf, wd);
        dash_pix_font_text(p, wf, wd, c * cw + (cw - w) / 2, head_y, POSTER_BLUE, 255);
    }

    dash_cal_cell_t cells[42];
    dash_clock_month_grid(tm->year, tm->mon, tm->mday, cells);
    const lv_font_t *df = &lv_font_montserrat_16;
    int dlh = df->line_height;
    for (int i = 0; i < 42; ++i) {
        int r = i / 7, c = i % 7;
        int cx = c * cw + cw / 2;
        int cy = grid_y0 + r * ch + ch / 2;
        char nb[4];
        snprintf(nb, sizeof(nb), "%d", cells[i].mday);
        int nw = dash_pix_font_width(df, nb);
        int nx = cx - nw / 2;
        int ny = cy - dlh / 2;

        if (cells[i].is_today) {
            draw_aa_circle(p, (float)cx - 0.5f, (float)cy - 0.5f, 12.5f, POSTER_BLUE);
            dash_pix_font_text(p, df, nb, nx, ny, POSTER_BG, 255);
        } else {
            uint32_t col = cells[i].in_month ? POSTER_BLUE : POSTER_DIM;
            dash_pix_font_text(p, df, nb, nx, ny, col, 255);
            if (cells[i].lunar_first) {
                uint32_t ucol = cells[i].in_month ? POSTER_BLUE : 0x3D64C2;
                dash_pix_rect(p, cx - 7, cy + 10, 14, 2, dash_argb(ucol));
            }
        }
    }
    dash_pix_commit(p);
}

static void poster_build(lv_obj_t *parent)
{
    memset(&s_poster, 0, sizeof(s_poster));
    s_poster.last_hm = s_poster.last_day = -2;

    rect(parent, 0, 0, DASH_UI_W, DASH_UI_H, POSTER_BG, 0);

    /* Top poster header: year-month + lunar/weekday on left, big 48px coral time on right */
    s_poster.ym_lbl = make_label(parent, 12, 16, 98, body_font(), POSTER_PINK, LV_TEXT_ALIGN_LEFT);
    s_poster.sub_lbl = make_label(parent, 12, 42, 98, is_zh() ? &dash_font_zh16 : &lv_font_montserrat_14,
                                  POSTER_PINK, LV_TEXT_ALIGN_LEFT);
    s_poster.time_lbl = make_label(parent, 102, 22, 126, &dash_font_clock, POSTER_PINK, LV_TEXT_ALIGN_RIGHT);

    if (dash_pix_create(&s_poster.cal, parent, POSTER_W, POSTER_H)) {
        lv_obj_set_pos(s_poster.cal.img, (DASH_UI_W - POSTER_W) / 2, 86);
        lv_obj_set_clickable(s_poster.cal.img, false);
    }
}

static void poster_update(const dash_clock_tm_t *tm, const dash_clock_env_t *env, bool force)
{
    (void)env;
    int hm = tm->valid ? tm->h * 60 + tm->m : -1;
    int day = tm->valid ? tm->year * 400 + tm->mon * 32 + tm->mday : -1;

    if (force || hm != s_poster.last_hm) {
        s_poster.last_hm = hm;
        char tb[16];
        if (tm->valid) snprintf(tb, sizeof(tb), "%02d:%02d", tm->h, tm->m);
        else snprintf(tb, sizeof(tb), "--:--");
        set_lbl(s_poster.time_lbl, tb);
    }
    if (force || day != s_poster.last_day) {
        s_poster.last_day = day;
        char ym[32], sub[32];
        if (!tm->valid) {
            snprintf(ym, sizeof(ym), "%s", dash_tr(S_CLOCK_NO_TIME));
            sub[0] = '\0';
        } else if (is_zh()) {
            snprintf(ym, sizeof(ym), dash_tr(S_CLOCK_YM_ZH_FMT), tm->year, tm->mon);
            dash_lunar_t lu;
            if (dash_clock_lunar(tm->year, tm->mon, tm->mday, &lu)) {
                dash_clock_lunar_zh(&lu, sub, sizeof(sub));
            } else {
                int wd = (tm->wday >= 0 && tm->wday < 7) ? tm->wday : 0;
                snprintf(sub, sizeof(sub), "%s", dash_tr((dash_str_t)(S_WD_SUN + wd)));
            }
        } else {
            static const char *const mon_en[12] = {
                "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
            };
            static const char *const wd_full[7] = {
                "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
            };
            const char *m = (tm->mon >= 1 && tm->mon <= 12) ? mon_en[tm->mon - 1] : "---";
            int wd = (tm->wday >= 0 && tm->wday < 7) ? tm->wday : 0;
            snprintf(ym, sizeof(ym), "%s %d", m, tm->year);
            snprintf(sub, sizeof(sub), "%s", wd_full[wd]);
        }
        set_lbl(s_poster.ym_lbl, ym);
        set_lbl(s_poster.sub_lbl, sub);
        poster_draw_cal(tm);
    }
}

static void poster_free(void)
{
    dash_pix_destroy(&s_poster.cal);
    memset(&s_poster, 0, sizeof(s_poster));
}

/* ================================================================== 5. VFD */

#define VFD_BG 0x040B0C
#define VFD_GLASS 0x061214
#define VFD_OFF 0x0E2826
#define VFD_GLOW 0x1B6D5E
#define VFD_ON 0x4DF5D0
#define VFD_CORE 0xB8FFF0
#define VFD_W 216
#define VFD_H 100
#define VFD_DIG_H 76
#define VFD_SKEW 6

static struct {
    dash_pix_t digits;
    dash_pix_t footer;
    lv_obj_t *colon_top, *colon_bot;
    lv_obj_t *no_time_lbl;
    int last_hm, last_s, last_footer_key;
} s_vfd;

static void vfd_px_skew(dash_pix_t *p, int bx, int by, int lx, int ly, uint32_t argb)
{
    int dx = (VFD_SKEW * (VFD_DIG_H - 1 - ly)) / (VFD_DIG_H - 1);
    pix_put(p, bx + lx + dx, by + ly, argb);
}

/* Draw a beveled horizontal segment centered vertically at cy, spanning [x0..x1]. */
static void vfd_hseg(dash_pix_t *p, int bx, int by, int x0, int x1, int cy, int half_t, uint32_t argb)
{
    for (int dy = -half_t; dy <= half_t; ++dy) {
        int trim = dy < 0 ? -dy : dy;
        for (int x = x0 + trim; x <= x1 - trim; ++x) {
            vfd_px_skew(p, bx, by, x, cy + dy, argb);
        }
    }
}

/* Draw a beveled vertical segment centered horizontally at cx, spanning [y0..y1]. */
static void vfd_vseg(dash_pix_t *p, int bx, int by, int cx, int y0, int y1, int half_t, uint32_t argb)
{
    for (int dx = -half_t; dx <= half_t; ++dx) {
        int trim = dx < 0 ? -dx : dx;
        for (int y = y0 + trim; y <= y1 - trim; ++y) {
            vfd_px_skew(p, bx, by, cx + dx, y, argb);
        }
    }
}

static void vfd_draw_seg_layer(dash_pix_t *p, int bx, int by, uint8_t mask, int half_t, uint32_t argb)
{
    /* Digit box 40 x 76: A=0x01, B=0x02, C=0x04, D=0x08, E=0x10, F=0x20, G=0x40 */
    if (mask & 0x01) vfd_hseg(p, bx, by, 5, 34, 4, half_t, argb);      /* A */
    if (mask & 0x02) vfd_vseg(p, bx, by, 35, 6, 35, half_t, argb);     /* B */
    if (mask & 0x04) vfd_vseg(p, bx, by, 35, 40, 69, half_t, argb);    /* C */
    if (mask & 0x08) vfd_hseg(p, bx, by, 5, 34, 71, half_t, argb);     /* D */
    if (mask & 0x10) vfd_vseg(p, bx, by, 4, 40, 69, half_t, argb);     /* E */
    if (mask & 0x20) vfd_vseg(p, bx, by, 4, 6, 35, half_t, argb);      /* F */
    if (mask & 0x40) vfd_hseg(p, bx, by, 6, 33, 37, half_t, argb);     /* G */
}

static void vfd_draw_digit(dash_pix_t *p, int bx, int by, int digit)
{
    uint8_t on = dash_clock_seg7(digit);
    uint8_t off = (uint8_t)(0x7Fu & ~on);
    /* Ghost unlit segments */
    vfd_draw_seg_layer(p, bx, by, off, 3, dash_argb(VFD_OFF));
    /* Lit segments: soft phosphor halo + bright cyan tube + hot core */
    vfd_draw_seg_layer(p, bx, by, on, 4, dash_argb(VFD_GLOW));
    vfd_draw_seg_layer(p, bx, by, on, 3, dash_argb(VFD_ON));
    vfd_draw_seg_layer(p, bx, by, on, 1, dash_argb(VFD_CORE));
}

static void vfd_draw_hhmm(const dash_clock_tm_t *tm)
{
    dash_pix_t *p = &s_vfd.digits;
    if (!p->px) return;
    dash_pix_clear(p, dash_argb(VFD_GLASS));

    int d[4] = {-1, -1, -1, -1};
    if (tm->valid) {
        d[0] = tm->h / 10;
        d[1] = tm->h % 10;
        d[2] = tm->m / 10;
        d[3] = tm->m % 10;
    }
    static const int xs[4] = {4, 52, 114, 162};
    for (int i = 0; i < 4; ++i) {
        vfd_draw_digit(p, xs[i], 12, d[i]);
    }

    /* Subtle horizontal VFD grid mesh every 3 scanlines */
    for (int y = 0; y < p->h; y += 3) {
        uint32_t *row = p->px + (size_t)y * (size_t)p->w;
        for (int x = 0; x < p->w; ++x) {
            uint32_t c = row[x];
            uint32_t r = (((c >> 16) & 0xFF) * 7u) >> 3;
            uint32_t g = (((c >> 8) & 0xFF) * 7u) >> 3;
            uint32_t b = ((c & 0xFF) * 7u) >> 3;
            row[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    dash_pix_commit(p);
}

static void vfd_draw_footer(const dash_clock_tm_t *tm, const dash_clock_env_t *env)
{
    dash_pix_t *p = &s_vfd.footer;
    if (!p->px) return;
    dash_pix_clear(p, dash_argb(VFD_BG));
    if (!tm->valid) {
        dash_pix_commit(p);
        return;
    }
    static const char *const wd_up[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    char line1[24];
    snprintf(line1, sizeof(line1), "%02d-%02d %s", tm->mon, tm->mday,
             wd_up[tm->wday >= 0 && tm->wday < 7 ? tm->wday : 0]);
    int w1 = dash_pix_text_width(line1, 2);
    dash_pix_text(p, line1, (p->w - w1) / 2, 2, 2, dash_argb(0x3EC9AB));

    if (env->sensor_valid) {
        char line2[24];
        snprintf(line2, sizeof(line2), "%.1fC  %d%%", (double)env->temp_c, (int)lroundf(env->humidity));
        int w2 = dash_pix_text_width(line2, 2);
        dash_pix_text(p, line2, (p->w - w2) / 2, 26, 2, dash_argb(0x28907E));
    }
    dash_pix_commit(p);
}

static void vfd_build(lv_obj_t *parent)
{
    memset(&s_vfd, 0, sizeof(s_vfd));
    s_vfd.last_hm = s_vfd.last_s = s_vfd.last_footer_key = -2;

    rect(parent, 0, 0, DASH_UI_W, DASH_UI_H, VFD_BG, 0);

    /* Vintage faceplate silkscreen header */
    rect(parent, 16, 30, 56, 1, 0x153D3A, 0);
    rect(parent, DASH_UI_W - 72, 30, 56, 1, 0x153D3A, 0);
    lv_obj_t *brand = make_label(parent, 74, 23, 92, &lv_font_montserrat_12, 0x266E66, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(brand, "KIKI VFD-24");

    /* Glass vacuum tube bezel */
    lv_obj_t *glass = rect(parent, 8, 60, 224, 134, VFD_GLASS, 10);
    lv_obj_set_style_border_width(glass, 1, 0);
    lv_obj_set_style_border_color(glass, lv_color_hex(0x184540), 0);

    if (dash_pix_create(&s_vfd.digits, glass, VFD_W, VFD_H)) {
        lv_obj_set_pos(s_vfd.digits.img, 4, 17);
        lv_obj_set_clickable(s_vfd.digits.img, false);
    }

    /* Blinking colon dots (small objects, slight italic offset to match VFD_SKEW) */
    s_vfd.colon_top = rect(glass, 109, 49, 6, 6, VFD_ON, 1);
    s_vfd.colon_bot = rect(glass, 105, 77, 6, 6, VFD_ON, 1);

    if (dash_pix_create(&s_vfd.footer, parent, 216, 44)) {
        lv_obj_set_pos(s_vfd.footer.img, 12, 218);
        lv_obj_set_clickable(s_vfd.footer.img, false);
    }
    s_vfd.no_time_lbl = make_label(parent, 12, 226, DASH_UI_W - 24, small_font(), 0x2A7E72, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(s_vfd.no_time_lbl, dash_tr(S_CLOCK_NO_TIME));
    lv_obj_set_hidden(s_vfd.no_time_lbl, true);
}

static void vfd_update(const dash_clock_tm_t *tm, const dash_clock_env_t *env, bool force)
{
    int hm = tm->valid ? tm->h * 60 + tm->m : -1;
    int sec = tm->valid ? tm->s : -1;

    if (force || hm != s_vfd.last_hm) {
        s_vfd.last_hm = hm;
        vfd_draw_hhmm(tm);
    }
    if (force || sec != s_vfd.last_s) {
        s_vfd.last_s = sec;
        bool lit = !tm->valid || (tm->s % 2 == 0);
        uint32_t col = lit ? VFD_ON : VFD_OFF;
        lv_obj_set_style_bg_color(s_vfd.colon_top, lv_color_hex(col), 0);
        lv_obj_set_style_bg_color(s_vfd.colon_bot, lv_color_hex(col), 0);
    }

    int t10 = env->sensor_valid ? (int)lroundf(env->temp_c * 10.0f) : 0;
    int hum = env->sensor_valid ? (int)lroundf(env->humidity) : 0;
    int day = tm->valid ? tm->mon * 32 + tm->mday : -1;
    int fkey = (day << 16) ^ (env->sensor_valid ? (1 << 15) ^ (t10 << 7) ^ hum : 0);
    if (force || fkey != s_vfd.last_footer_key) {
        s_vfd.last_footer_key = fkey;
        vfd_draw_footer(tm, env);
        show(s_vfd.no_time_lbl, !tm->valid);
    }
}

static void vfd_free(void)
{
    dash_pix_destroy(&s_vfd.digits);
    dash_pix_destroy(&s_vfd.footer);
    memset(&s_vfd, 0, sizeof(s_vfd));
}

/* ================================================================== 6. WORD */

#define WORD_BG 0x100E16
#define WORD_CARD 0x15131E
#define WORD_DIM 0x353046
#define WORD_LIT 0xFFF7EB

static struct {
    bool zh_mode;
    /* Chinese: two stacked equal-width zh20 labels (dim grid + lit overlay) */
    lv_obj_t *dim_lbl;
    lv_obj_t *lit_lbl;
    /* English: QlockTwo 10x11 matrix + 4 corner minute dots drawn in PSRAM */
    dash_pix_t en_pix;
    lv_obj_t *no_time_lbl;
    int last_hm;
} s_word;

static void word_build_zh_text(char *buf, size_t cap, const bool *lit)
{
    int rows = 0, cols = 0;
    dash_clock_word_dims(true, &rows, &cols);
    size_t pos = 0;
    buf[0] = '\0';
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const char *ch = (!lit || lit[r * cols + c]) ? dash_clock_word_cell(true, r, c) : "\xE3\x80\x80"; /* U+3000 */
            size_t len = strlen(ch);
            if (pos + len + 2 >= cap) return;
            memcpy(buf + pos, ch, len);
            pos += len;
        }
        if (r + 1 < rows) buf[pos++] = '\n';
    }
    buf[pos] = '\0';
}

static void word_draw_en(const dash_clock_tm_t *tm)
{
    dash_pix_t *p = &s_word.en_pix;
    if (!p->px) return;
    dash_pix_clear(p, dash_argb(WORD_CARD));

    int rows = 0, cols = 0;
    dash_clock_word_dims(false, &rows, &cols);
    bool lit[DASH_CLOCK_WORD_MAX_CELLS] = {0};
    int dots = tm->valid ? dash_clock_word_lit(false, tm->h, tm->m, lit, rows * cols) : 0;

    /* 4 corner minute dots (+1..+4 min): TL, TR, BR, BL */
    static const int corner[4][2] = {{7, 7}, {204, 7}, {204, 214}, {7, 214}};
    for (int i = 0; i < 4; ++i) {
        dash_pix_rect(p, corner[i][0], corner[i][1], 5, 5, dash_argb(i < dots ? T_ACCENT : WORD_DIM));
    }

    /* 10x11 pixel letters (scale=2 -> 10x14 glyph in 17x19 cell -> 187x190 matrix) */
    const int x0 = 18, y0 = 20, cw = 17, ch = 19;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const char *s = dash_clock_word_cell(false, r, c);
            uint32_t col = (tm->valid && lit[r * cols + c]) ? WORD_LIT : WORD_DIM;
            dash_pix_text(p, s, x0 + c * cw, y0 + r * ch, 2, dash_argb(col));
        }
    }
    dash_pix_commit(p);
}

static void word_build(lv_obj_t *parent)
{
    memset(&s_word, 0, sizeof(s_word));
    s_word.zh_mode = is_zh();
    s_word.last_hm = -2;

    rect(parent, 0, 0, DASH_UI_W, DASH_UI_H, WORD_BG, 0);

    lv_obj_t *card = rect(parent, 12, 36, 216, 236, WORD_CARD, 12);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x242032), 0);

    if (s_word.zh_mode) {
        /* 8x8 zh20 (20px wide, 23px tall) + letter_space 5 -> 195px wide, + line_space 5 -> 219px tall */
        char full[256];
        word_build_zh_text(full, sizeof(full), NULL);

        lv_obj_t *dim = s_word.dim_lbl = lv_label_create(card);
        lv_obj_set_pos(dim, 12, 11);
        lv_obj_set_size(dim, 196, 222);
        lv_obj_set_style_text_font(dim, &dash_font_zh20, 0);
        lv_obj_set_style_text_color(dim, lv_color_hex(WORD_DIM), 0);
        lv_obj_set_style_text_letter_space(dim, 5, 0);
        lv_obj_set_style_text_line_space(dim, 5, 0);
        lv_obj_set_style_text_align(dim, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_text(dim, full);

        lv_obj_t *lit = s_word.lit_lbl = lv_label_create(card);
        lv_obj_set_pos(lit, 12, 11);
        lv_obj_set_size(lit, 196, 222);
        lv_obj_set_style_text_font(lit, &dash_font_zh20, 0);
        lv_obj_set_style_text_color(lit, lv_color_hex(WORD_LIT), 0);
        lv_obj_set_style_text_letter_space(lit, 5, 0);
        lv_obj_set_style_text_line_space(lit, 5, 0);
        lv_obj_set_style_text_align(lit, LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_text(lit, "");
    } else if (dash_pix_create(&s_word.en_pix, card, 216, 226)) {
        lv_obj_set_pos(s_word.en_pix.img, 0, 5);
        lv_obj_set_clickable(s_word.en_pix.img, false);
    }

    s_word.no_time_lbl = make_label(parent, 12, 282, DASH_UI_W - 24, small_font(), T_MUTED, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(s_word.no_time_lbl, dash_tr(S_CLOCK_NO_TIME));
    lv_obj_set_hidden(s_word.no_time_lbl, true);
}

static void word_update(const dash_clock_tm_t *tm, const dash_clock_env_t *env, bool force)
{
    (void)env;
    int hm = tm->valid ? tm->h * 60 + tm->m : -1;
    if (!force && hm == s_word.last_hm) return;
    s_word.last_hm = hm;

    show(s_word.no_time_lbl, !tm->valid);
    if (s_word.zh_mode) {
        if (!tm->valid) {
            set_lbl(s_word.lit_lbl, "");
            return;
        }
        int rows = 0, cols = 0;
        dash_clock_word_dims(true, &rows, &cols);
        bool lit[DASH_CLOCK_WORD_MAX_CELLS] = {0};
        dash_clock_word_lit(true, tm->h, tm->m, lit, rows * cols);
        char buf[256];
        word_build_zh_text(buf, sizeof(buf), lit);
        set_lbl(s_word.lit_lbl, buf);
    } else {
        word_draw_en(tm);
    }
}

static void word_free(void)
{
    dash_pix_destroy(&s_word.en_pix);
    memset(&s_word, 0, sizeof(s_word));
}

/* ================================================================== table */

const dash_clock_face_ops_t dash_clock_faces[DASH_CLOCK_STYLES] = {
    [DASH_CLOCK_PIXEL]  = {pixel_build,  pixel_update,  pixel_free},
    [DASH_CLOCK_FLIP]   = {flip_build,   flip_update,   flip_free},
    [DASH_CLOCK_RECT]   = {rect_build,   rect_update,   rect_free},
    [DASH_CLOCK_BIG]    = {big_build,    big_update,    big_free},
    [DASH_CLOCK_POSTER] = {poster_build, poster_update, poster_free},
    [DASH_CLOCK_VFD]    = {vfd_build,    vfd_update,    vfd_free},
    [DASH_CLOCK_WORD]   = {word_build,   word_update,   word_free},
};
