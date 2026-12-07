#pragma once

#include "lvgl.h"

void dash_sit_notice_show(lv_display_t *display, bool demo, bool animate, lv_event_cb_t dismiss);
void dash_sit_notice_hide(void);
bool dash_sit_notice_is_open(void);
