#pragma once
#include "dash_proxy.h"
#include "lvgl.h"

void dash_proxy_ui_create(lv_obj_t *tile);
void dash_proxy_ui_destroy(void);
void dash_proxy_ui_update(const dash_proxy_t *st, int64_t now);
void dash_proxy_ui_step(int delta);
void dash_proxy_ui_set_tab(int tab);
int dash_proxy_ui_get_tab(void);
