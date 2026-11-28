/* Tools > Music: the Now Playing pushed over kikimusic. Allocated only while open. */
#pragma once

#include "dash_ui.h"

void dash_music_ui_create(lv_obj_t *pane);
void dash_music_ui_update(const dash_music_t *m, int64_t now);
void dash_music_ui_destroy(void);
