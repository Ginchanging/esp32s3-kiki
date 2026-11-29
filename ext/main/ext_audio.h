#pragma once

#include "esp_err.h"

esp_err_t ext_play_test_tone(void);
/* Starts the built-in song in its own task and returns at once. */
esp_err_t ext_start_song(void);
/* Queues an arcade sound (dash_sfx_t 1..5) and returns at once. A newer sound replaces one
 * still waiting; the channel stays open 1.5 s after the last sound, so a spinning wheel's
 * clicks have no start-up gap or pop. Dropped while the test tone or the song plays. */
void ext_trigger_sfx(uint8_t sfx);
