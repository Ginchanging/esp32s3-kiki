#pragma once

#include <stdint.h>

/* UDP request/reply, all words big-endian. Each poll renews the subscription.
 * The reply carries recent reports so a lost packet need not lose a radar edge. */
#define KIKI_EXT_IP "192.168.77.1"
#define KIKI_EXT_PORT 48772
#define KIKI_EXT_MAGIC UINT32_C(0x4b455831) /* KEX1 */
#define KIKI_EXT_POLL 1
#define KIKI_EXT_TONE 2
#define KIKI_EXT_RADAR_HISTORY 8
#define KIKI_EXT_NO_SAMPLE UINT32_MAX

typedef struct {
    uint32_t magic, nonce, command;
} kiki_ext_request_t;

typedef struct {
    uint32_t seq, age_ms, distance_cm;
} kiki_ext_radar_t;

typedef struct {
    uint32_t magic, nonce, boot_id, uptime_ms, result;
    uint32_t temp_age_ms, temp_centi, humidity_centi, radar_baud, radar_count;
    kiki_ext_radar_t radar[KIKI_EXT_RADAR_HISTORY];
} kiki_ext_reply_t;
