/* Tools > Status: four signs to pick, then one hung full screen (DND, ON AIR, BRB, REST,
 * or a custom note set over serial). The LED follows the sign shown. */
#pragma once

#include "dash_ui.h"

void dash_sign_ui_create(lv_obj_t *pane); /* the picker */
void dash_sign_ui_destroy(void);          /* forget objects deleted with their screen */
void dash_sign_ui_turn(int steps);        /* knob: move the picker's focus */
void dash_sign_ui_click(void);            /* knob: hang the focused sign, or take it down */
/* Full-screen sign on scr (above every page); DASH_SIGN_OFF takes it down. */
void dash_sign_ui_show(lv_obj_t *scr, dash_sign_mode_t mode);
dash_sign_mode_t dash_sign_ui_mode(void);
void dash_sign_ui_set_custom(const char *utf8);
void dash_sign_ui_tick(void); /* about once a second: BRB minutes */
