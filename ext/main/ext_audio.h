#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "dash_sfx.h"
#include "driver/i2s_std.h"
#include "esp_err.h"

#define EXT_AUDIO_CHUNK 160 /* frames per write */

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

/* For the record player (ext_music.c). Claim the speaker, waiting up to wait_ms while sounds
 * finish; then open I2S at the song's rate, write stereo chunks (the volume applies), close,
 * and release. */
bool ext_audio_claim(int wait_ms);
void ext_audio_release(void);
esp_err_t ext_audio_open(uint32_t rate, i2s_chan_handle_t *tx);
void ext_audio_close(i2s_chan_handle_t tx);
esp_err_t ext_audio_write(i2s_chan_handle_t tx, int16_t buffer[EXT_AUDIO_CHUNK][2]);
