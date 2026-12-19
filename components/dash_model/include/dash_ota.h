/* Device-side OTA state shared with the simulator. No ESP headers. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DASH_OTA_IDLE = 0,
    DASH_OTA_DOWNLOADING,
    DASH_OTA_VERIFYING,
    DASH_OTA_COUNTDOWN,
    DASH_OTA_VALIDATING,
    DASH_OTA_SUCCEEDED,
    DASH_OTA_FAILED,
    DASH_OTA_ROLLED_BACK,
} dash_ota_phase_t;

typedef struct {
    dash_ota_phase_t phase;
    uint32_t received, total;
    uint8_t countdown;
} dash_ota_status_t;

/* USB flashing preserves the previous OTA result in NVS. A saved success
 * can only confirm the same image, once this boot has passed verification. */
static inline dash_ota_phase_t dash_ota_report_phase(dash_ota_phase_t saved, bool target_running, bool verified)
{
    if (saved != DASH_OTA_SUCCEEDED) return saved;
    if (!target_running) return DASH_OTA_FAILED;
    return verified ? DASH_OTA_SUCCEEDED : DASH_OTA_VALIDATING;
}
