#pragma once

/* Between the extension link (app_ext.c) and the relayed updates (app_ext_ota.c). */
#include <stdbool.h>

#include "kiki_ext_protocol.h"

/* A KEXI answer, or NULL when the extension did not answer. sensor_ok: the
 * extension still answers sensor polls (so a missing KEXI means old firmware). */
void app_ext_ota_note_info(const kiki_ext_info_t *info, bool sensor_ok);
/* The board left the hotspot: forget what the extension reported. */
void app_ext_ota_link_lost(void);
/* Poll KEXI faster while an update waits for the extension to come back. */
bool app_ext_ota_waiting(void);
