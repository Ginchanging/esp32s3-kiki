#pragma once

#include <stdbool.h>

#include "esp_netif.h"
#include "kiki_ext_protocol.h"

/* Updates relayed by the main board (KEXO) and the boot check that follows. */

/* Healthy = what a new image must show before it is kept. */
typedef bool (*ext_ota_healthy_fn)(void);

/* After storage is ready. Resolves the last relayed update, keeps a USB-flashed
 * image at once, or starts the check that keeps or rolls back a relayed one. */
void ext_ota_boot(ext_ota_healthy_fn healthy);

/* Starts the TCP receiver on the hotspot interface. password stays valid. */
void ext_ota_start(esp_netif_t *ap, const char *password);

/* Fills everything in a KEXI reply except magic and nonce. */
void ext_ota_fill_info(kiki_ext_info_t *info, uint32_t boot_id);
