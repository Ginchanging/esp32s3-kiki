/* Tools > Arcade: "catch the dried fish" and a decision wheel, both driven by the knob.
 * Everything visible is allocated while the tool is open; scores, the mute switch and the
 * custom wheel survive in RAM (the app persists them through the save callback). */
#pragma once

#include "dash_ui.h"

void dash_arcade_ui_create(lv_obj_t *pane);
void dash_arcade_ui_destroy(void);
void dash_arcade_ui_turn(int steps);
void dash_arcade_ui_click(void);
/* The shared back button: a game goes back to the arcade's own menu (true), the menu to Tools. */
bool dash_arcade_ui_back(void);
void dash_arcade_ui_set_sfx_cb(dash_ui_sfx_cb_t cb);
void dash_arcade_ui_set_save_cb(dash_ui_arcade_save_cb_t cb);
void dash_arcade_ui_restore(uint32_t fish_best, bool muted);
int dash_arcade_ui_set_custom(const char *csv);
