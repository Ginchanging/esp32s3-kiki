#pragma once

#include "esp_err.h"

esp_err_t ext_play_test_tone(void);
/* Starts the built-in song in its own task and returns at once. */
esp_err_t ext_start_song(void);
