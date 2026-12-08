#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_netif.h"
#include "kiki_ext_protocol.h"

/* Kiki's records (KEXM): receives one song at a time from the main board into PSRAM and
 * plays it on the speaker while it arrives. See kiki_ext_protocol.h. */
void ext_music_start(esp_netif_t *ap, const char *password);
/* A KEXM UDP command; fills the answer (network byte order). */
void ext_music_command(uint32_t command, kiki_ext_music_t *reply);
void ext_music_pause(void); /* the timer chime takes over */
void ext_music_ota(bool active); /* stop playback and reject new loads during OTA */
void ext_music_print_status(const char *prefix);
