#pragma once

#include "dash_sfx.h"
#include "esp_err.h"

esp_err_t ext_play_test_tone(void);
/* Starts the built-in song in its own task and returns at once. */
esp_err_t ext_start_song(void);
/* Queue a sound without waiting. Keep the timer chime ahead of ordinary sounds and keep I2S
 * open for 1.5 s between sounds. The diagnostic tone and song own the channel while playing. */
void ext_trigger_sfx(dash_sfx_t sfx);
/* Speaker volume level 0..20 (KIKI_EXT_VOLUME_STEP % each; 10 = the original loudness). It
 * applies at once, also to a sound or the song already playing. Kept in RAM only: the main
 * board sends its level again after a restart. */
void ext_audio_set_volume(int level);
int ext_audio_volume(void);
