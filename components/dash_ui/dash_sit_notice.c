#include "dash_sit_notice.h"

#include <math.h>
#include <string.h>

#include "dash_cat.h"
#include "dash_i18n.h"
#include "dash_pix.h"
#include "dash_theme.h"
#include "dash_ui.h"
#include "sprites/dash_sprites.h"

LV_FONT_DECLARE(dash_font_zh12)
LV_FONT_DECLARE(dash_font_zh20)

#define IRIS_Y 118
#define IRIS_START_RADIUS 240
#define IRIS_END_RADIUS 80
#define IRIS_MS 600u
#define STRETCH_HOLD_MS 800u /* end of the crouch and reach frames */
#define SUBTITLE_FADE_MS 300u
#define END_MS (STRETCH_HOLD_MS + SUBTITLE_FADE_MS)
#define TAP_SLOP 10
#define CAT_SCALE 4

static struct {
    lv_obj_t *root, *iris, *narration, *hint, *demo;
    lv_timer_t *timer;
    lv_event_cb_t dismiss;
    lv_indev_t *pointer;
    lv_point_t press;
    dash_pix_t cat;
    lv_image_dsc_t mask_image;
    uint8_t *mask;
    uint32_t started;
    int radius, look;
    lv_opa_t text_opa;
} view;

static lv_obj_t *rect(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    if (!obj) return NULL;
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
    return obj;
}

static lv_obj_t *caption(int y, const lv_font_t *font, uint32_t color, dash_str_t text)
{
    lv_obj_t *label = lv_label_create(view.root);
    lv_obj_set_pos(label, 12, y);
    lv_obj_set_width(label, DASH_UI_W - 24);
    lv_obj_set_clickable(label, false);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, dash_tr(text));
    return label;
}

static void build_room(void)
{
    view.mask = dash_pix_alloc(DASH_UI_W * DASH_UI_H);
    if (!view.mask) return;

    lv_obj_t *room = rect(view.root, 0, 0, DASH_UI_W, DASH_UI_H, T_WALL);
    if (!room || !dash_pix_create(&view.cat, room, DASH_SPR_W * CAT_SCALE, DASH_SPR_H * CAT_SCALE)) {
        if (room) lv_obj_delete(room);
        dash_pix_free(view.mask);
        view.mask = NULL;
        return;
    }

    rect(room, 0, 138, DASH_UI_W, DASH_UI_H - 138, T_FLOOR);
    rect(room, 0, 138, DASH_UI_W, 3, T_FLOOR_EDGE);
    lv_obj_t *rug = rect(room, 53, 155, 134, 30, T_RUG);
    lv_obj_set_style_radius(rug, LV_RADIUS_CIRCLE, 0);

    lv_obj_t *window = rect(room, 69, 58, 51, 43, T_FRAME);
    lv_obj_t *sky = rect(window, 3, 3, 45, 36, 0x748CA9);
    lv_obj_set_style_bg_grad_color(sky, lv_color_hex(0xB9AFBB), 0);
    lv_obj_set_style_bg_grad_dir(sky, LV_GRAD_DIR_VER, 0);
    lv_obj_t *sun = rect(sky, 29, 5, 9, 9, T_WARN);
    lv_obj_set_style_radius(sun, LV_RADIUS_CIRCLE, 0);
    rect(window, 24, 3, 2, 36, T_FRAME);
    rect(window, 3, 20, 45, 2, T_FRAME);

    lv_obj_t *leaf = rect(room, 43, 116, 11, 17, 0x5DBB7E);
    lv_obj_set_style_radius(leaf, LV_RADIUS_CIRCLE, 0);
    leaf = rect(room, 49, 122, 13, 12, 0x7BD389);
    lv_obj_set_style_radius(leaf, LV_RADIUS_CIRCLE, 0);
    rect(room, 43, 133, 17, 4, 0xB78262);
    rect(room, 45, 137, 13, 11, 0x9C6B4E);

    lv_obj_set_pos(view.cat.img, (DASH_UI_W - DASH_SPR_W * CAT_SCALE) / 2, 50);
    lv_obj_set_clickable(view.cat.img, false);
    lv_obj_move_foreground(view.cat.img);

    /* The black A8 mask blends straight into the panel's draw buffer. Rounded
     * child clipping would allocate an extra ARGB layer on the internal heap. */
    view.mask_image = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8,
                   .w = DASH_UI_W, .h = DASH_UI_H, .stride = DASH_UI_W},
        .data_size = DASH_UI_W * DASH_UI_H,
        .data = view.mask,
    };
    view.iris = lv_image_create(view.root);
    lv_obj_set_clickable(view.iris, false);
    lv_obj_set_style_image_recolor(view.iris, lv_color_black(), 0);
    lv_obj_set_style_image_recolor_opa(view.iris, LV_OPA_COVER, 0);
    lv_image_set_src(view.iris, &view.mask_image);
}

static void draw_iris(int radius)
{
    if (radius == view.radius) return;
    view.radius = radius;

    const int center_x = DASH_UI_W / 2;
    for (int y = 0; y < DASH_UI_H; ++y) {
        float dy = y + 0.5f - IRIS_Y;
        float square = radius * radius - dy * dy;
        float half_width = square > 0 ? sqrtf(square) : 0;
        int span = LV_MIN((int)half_width, center_x);
        int outside = center_x - span;
        uint8_t *row = view.mask + y * DASH_UI_W;
        memset(row, LV_OPA_COVER, outside);
        memset(row + outside, LV_OPA_TRANSP, 2 * span);
        memset(row + center_x + span, LV_OPA_COVER, outside);
        if (outside) { /* blend the two boundary pixels of this scan line */
            lv_opa_t edge = (lv_opa_t)((1.0f - (half_width - span)) * LV_OPA_COVER);
            row[outside - 1] = row[center_x + span] = edge;
        }
    }
    lv_obj_invalidate(view.iris);
}

static void render(uint32_t elapsed)
{
    if (view.iris) {
        uint32_t left = IRIS_MS - LV_MIN(elapsed, IRIS_MS);
        int radius = IRIS_END_RADIUS + (IRIS_START_RADIUS - IRIS_END_RADIUS) * left * left / (IRIS_MS * IRIS_MS);
        draw_iris(radius);

        int look = elapsed < STRETCH_HOLD_MS ? dash_cat_sit_look(elapsed) : DASH_LOOK_BREAK_STRETCH_HOLD;
        if (view.look != look) {
            view.look = look;
            dash_pix_clear(&view.cat, 0);
            dash_cat_draw_look_into(&view.cat, look, 0, 0, CAT_SCALE);
            dash_pix_commit(&view.cat);
        }
    }

    uint32_t fade = elapsed > STRETCH_HOLD_MS ? LV_MIN(elapsed - STRETCH_HOLD_MS, SUBTITLE_FADE_MS) : 0;
    lv_opa_t opa = (lv_opa_t)(fade * LV_OPA_COVER / SUBTITLE_FADE_MS);
    if (opa != view.text_opa) {
        view.text_opa = opa;
        lv_obj_set_style_text_opa(view.narration, opa, 0);
        lv_obj_set_style_text_opa(view.hint, opa, 0);
        if (view.demo) lv_obj_set_style_text_opa(view.demo, opa, 0);
    }
}

static void tick(lv_timer_t *timer)
{
    uint32_t elapsed = lv_tick_elaps(view.started);
    render(elapsed);
    if (elapsed >= END_MS) {
        lv_timer_delete(timer);
        view.timer = NULL;
    }
}

static void touch(lv_event_t *event)
{
    lv_indev_t *indev = lv_event_get_indev(event);
    if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) return;

    lv_event_code_t code = lv_event_get_code(event);
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    if (code == LV_EVENT_PRESSED) {
        view.pointer = indev;
        view.press = point;
    } else if (view.pointer == indev) {
        int dx = point.x - view.press.x, dy = point.y - view.press.y;
        if (dx * dx + dy * dy > TAP_SLOP * TAP_SLOP) {
            view.pointer = NULL;
            if (code == LV_EVENT_PRESSING) lv_indev_wait_release(indev);
        } else if (code == LV_EVENT_SHORT_CLICKED) {
            view.dismiss(event);
        }
    }
}

void dash_sit_notice_show(lv_display_t *display, bool demo, bool animate, lv_event_cb_t dismiss)
{
    if (view.root) return;
    view.root = rect(lv_display_get_layer_top(display), 0, 0, DASH_UI_W, DASH_UI_H, 0x000000);
    if (!view.root) return;
    view.dismiss = dismiss;
    lv_obj_set_clickable(view.root, true);
    lv_obj_set_gesture_bubble(view.root, false);
    lv_obj_add_event_cb(view.root, touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(view.root, touch, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(view.root, touch, LV_EVENT_SHORT_CLICKED, NULL);
    for (lv_indev_t *indev = lv_indev_get_next(NULL); indev; indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_display(indev) == display && lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER &&
            lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED) {
            lv_indev_wait_release(indev);
        }
    }

    build_room();
    bool zh = dash_i18n_get() == DASH_LANG_ZH;
    const lv_font_t *small = zh ? &dash_font_zh12 : &lv_font_montserrat_12;
    view.narration = caption(214, zh ? &dash_font_zh20 : &lv_font_montserrat_16, T_TEXT, S_SIT_TEXT);
    lv_obj_set_style_text_line_space(view.narration, 2, 0);
    view.hint = caption(295, small, 0xADA2AD, S_SIT_HINT);
    if (demo) view.demo = caption(12, small, T_ACCENT, S_SIT_DEMO);

    view.radius = view.look = -1;
    view.text_opa = LV_OPA_COVER; /* initial label style */
    view.started = lv_tick_get();
    if (animate && view.iris) view.timer = lv_timer_create(tick, 40, NULL);
    render(view.timer ? 0 : END_MS);
}

void dash_sit_notice_hide(void)
{
    if (!view.root) return;
    if (view.timer) lv_timer_delete(view.timer);
    lv_obj_delete(view.root);
    dash_pix_destroy(&view.cat);
    dash_pix_free(view.mask);
    memset(&view, 0, sizeof(view));
}

bool dash_sit_notice_is_open(void)
{
    return view.root != NULL;
}
