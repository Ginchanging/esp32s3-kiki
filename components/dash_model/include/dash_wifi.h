#pragma once

#include <stdbool.h>
#include <stdint.h>

#define DASH_WIFI_CLIENTS 5
#define DASH_WIFI_NAME 64
#define DASH_EXT_VERSION 32

typedef enum {
    DASH_WIFI_IDLE,
    DASH_WIFI_PAUSING,
    DASH_WIFI_CONNECTING_DIRECT,
    DASH_WIFI_CONNECTING_HOTSPOT,
    DASH_WIFI_EXTENSION_UNAVAILABLE,
    DASH_WIFI_DIRECT_FAILED,
} dash_wifi_phase_t;

/* Mirrors campus_check_stage_t: how far the last connection check got. */
typedef enum {
    DASH_WIFI_STAGE_IDLE,
    DASH_WIFI_STAGE_SCAN_ERROR,
    DASH_WIFI_STAGE_NO_AP,
    DASH_WIFI_STAGE_AP_SECURITY,
    DASH_WIFI_STAGE_NEEDS_SETUP,
    DASH_WIFI_STAGE_CLOCK,
    DASH_WIFI_STAGE_AUTH,
    DASH_WIFI_STAGE_DHCP,
    DASH_WIFI_STAGE_HTTPS,
    DASH_WIFI_STAGE_ONLINE,
} dash_wifi_stage_t;

/* Why the board is offline, in words the Wi-Fi page can explain. */
typedef enum {
    DASH_WIFI_FAULT_NONE,
    DASH_WIFI_FAULT_HOTSPOT_FULL,
    DASH_WIFI_FAULT_HOTSPOT_MISSING,
    DASH_WIFI_FAULT_HOTSPOT_PASSWORD,
    DASH_WIFI_FAULT_HOTSPOT_NO_IP,
    DASH_WIFI_FAULT_CAMPUS_MISSING,
    DASH_WIFI_FAULT_CAMPUS_SECURITY,
    DASH_WIFI_FAULT_CAMPUS_REJECTED,
    DASH_WIFI_FAULT_CAMPUS_FULL,
    DASH_WIFI_FAULT_CAMPUS_NO_IP,
    DASH_WIFI_FAULT_NO_PROFILE,
    DASH_WIFI_FAULT_CLOCK,
    DASH_WIFI_FAULT_SIGNAL_LOST,
    DASH_WIFI_FAULT_TIMEOUT,
    DASH_WIFI_FAULT_SCAN,
    DASH_WIFI_FAULT_OTHER,
    DASH_WIFI_FAULT_COUNT
} dash_wifi_fault_t;

/* Does the extension run firmware that matches this main board? */
typedef enum {
    DASH_EXT_FW_UNKNOWN,  /* not reachable yet, or not asked */
    DASH_EXT_FW_MATCH,
    DASH_EXT_FW_MISMATCH, /* reports its version, but speaks another Wi-Fi protocol */
    DASH_EXT_FW_TOO_OLD,  /* answers sensor polls but has no version message: flash once over USB */
} dash_ext_fw_t;

/* Extension update relayed by the main board. */
typedef enum {
    DASH_EXT_OTA_IDLE,
    DASH_EXT_OTA_DOWNLOADING, /* main board fetching the image from the hub */
    DASH_EXT_OTA_SENDING,     /* streaming it to the extension */
    DASH_EXT_OTA_REBOOTING,   /* extension restarting and checking itself */
    DASH_EXT_OTA_SUCCEEDED,
    DASH_EXT_OTA_FAILED,
    DASH_EXT_OTA_ROLLED_BACK,
} dash_ext_ota_phase_t;

typedef struct {
    bool is_main;
    char name[DASH_WIFI_NAME];
    uint8_t mac[6];
} dash_wifi_client_t;

typedef struct {
    dash_wifi_phase_t phase;
    bool paired, have_profile, direct, online, busy;
    bool extension_known, upstream, held, held_by_main, list_valid;
    uint8_t count;
    dash_wifi_client_t clients[DASH_WIFI_CLIENTS];
    /* Last finished connection check, for the offline explanation. */
    bool check_valid, check_timed_out, connecting;
    uint8_t stage;   /* dash_wifi_stage_t */
    int16_t reason;  /* Wi-Fi disconnect reason, 0 if none */
    int16_t retry_s; /* seconds until the next retry, -1 if none */
    /* Extension firmware. */
    uint8_t ext_fw;      /* dash_ext_fw_t */
    uint8_t ext_ota;     /* dash_ext_ota_phase_t */
    uint8_t ext_ota_pct; /* 0-100 while downloading or sending */
    char ext_version[DASH_EXT_VERSION];
} dash_wifi_status_t;

/* Classify a failed check. hotspot: the check targeted the extension's hotspot. */
dash_wifi_fault_t dash_wifi_fault(bool hotspot, dash_wifi_stage_t stage, int reason, bool timed_out);
/* The fault the Wi-Fi page should explain now, or NONE while online / before any check. */
dash_wifi_fault_t dash_wifi_status_fault(const dash_wifi_status_t *status);
