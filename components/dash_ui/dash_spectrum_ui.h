#pragma once

#include "dash_spectrum.h"
#include "lvgl.h"

void dash_spectrum_ui_open(lv_obj_t *parent);
void dash_spectrum_ui_close(void);
bool dash_spectrum_ui_is_open(void);
void dash_spectrum_ui_update(const dash_spectrum_t *spectrum);
void dash_spectrum_ui_turn(int steps);
bool dash_spectrum_ui_back(void);
void dash_spectrum_ui_destroy(void);
