#pragma once

#include "dash_ui.h"

#define DASH_TOOL_TITLE_X 50

void dash_tools_ui_create(lv_obj_t *parent);
/* Knob focus ring on a menu card; DASH_TOOL_NONE hides it. */
void dash_tools_ui_focus(dash_tool_t tool);
void dash_sit_ui_create(lv_obj_t *parent);
void dash_sit_ui_update(const dash_sit_status_t *status);
void dash_sit_ui_destroy(void);
void dash_wifi_ui_create(lv_obj_t *parent);
void dash_wifi_ui_update(const dash_wifi_status_t *status);
void dash_wifi_ui_destroy(void);
void dash_tools_ui_destroy(void);
