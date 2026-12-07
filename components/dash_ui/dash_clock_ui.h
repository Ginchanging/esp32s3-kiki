/* Full-screen clock overlay opened from Control Center > Focus > Clock.
 * Tap or knob click exits; left/right swipe or knob turn cycles styles. */
#pragma once

#include "dash_clock.h"
#include "dash_ui.h"

/* Lightweight environment snapshot passed to clock faces (keeps dash_state_t out of BSS). */
typedef struct {
    int64_t utc;
    bool clock_valid;
    bool sensor_valid;
    float temp_c, humidity;
    bool night;
} dash_clock_env_t;

typedef struct {
    void (*build)(lv_obj_t *parent);
    void (*update)(const dash_clock_tm_t *tm, const dash_clock_env_t *env, bool force);
    /* Free dash_pix buffers and stop animations. Called AFTER face_root is deleted (or screen gone). */
    void (*free)(void);
} dash_clock_face_ops_t;

extern const dash_clock_face_ops_t dash_clock_faces[DASH_CLOCK_STYLES];

void dash_clock_ui_show(lv_obj_t *scr);
void dash_clock_ui_hide(void);
bool dash_clock_ui_is_open(void);
/* Language rebuild: objects went with the old screen; free pixel buffers and timers, keep open flag. */
void dash_clock_ui_destroy(void);
void dash_clock_ui_update(const dash_state_t *st, int64_t now, bool night);
void dash_clock_ui_step(int delta);
void dash_clock_ui_set_style(int style, bool show_hud);
int  dash_clock_ui_style(void);
void dash_clock_ui_restore_style(int style); /* no callback */
void dash_clock_ui_set_style_cb(dash_ui_clock_style_cb_t cb);
