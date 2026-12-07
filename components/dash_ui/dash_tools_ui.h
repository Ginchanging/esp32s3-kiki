#pragma once

#include "dash_ui.h"

#define DASH_TOOL_TITLE_X 50

void dash_tools_ui_create(lv_obj_t *parent);
/* Tools, Arcade and Status share one timer. Clear before hiding or deleting the outlined card. */
void dash_menu_focus_show(lv_obj_t *card);
void dash_menu_focus_clear(void);
void dash_tools_ui_focus(dash_tool_t tool);
void dash_sit_ui_create(lv_obj_t *parent);
void dash_sit_ui_update(const dash_sit_status_t *status);
void dash_sit_ui_destroy(void);
void dash_wifi_ui_create(lv_obj_t *parent);
void dash_wifi_ui_update(const dash_wifi_status_t *status);
void dash_wifi_ui_open_spectrum(const dash_spectrum_t *spectrum);
void dash_wifi_ui_destroy(void);
void dash_tools_ui_destroy(void);
