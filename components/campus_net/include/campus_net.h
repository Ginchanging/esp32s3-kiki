/*
 * Campus Wi-Fi (SYSU-SECURE-2.4G, WPA2-Enterprise PEAP) + the "@sysu" USB
 * serial command protocol used by campus.py. Extracted from the original
 * campus.c; NVS layout (partition "campus_nvs", namespaces "profile" and
 * "diagnostics") is unchanged so saved NetID credentials survive reflashing.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAMPUS_NVS_PARTITION "campus_nvs"
#define CAMPUS_USB_PREFIX "@sysu "

typedef struct {
    bool have_profile; /* NetID saved */
    bool connecting;   /* a connection attempt is running */
    bool online;       /* has an IPv4 address */
    uint32_t ip;       /* network byte order, 0 if none */
    uint32_t gateway;  /* network byte order, 0 if none */
    bool hotspot;      /* dashboard is using the extension's WPA2 network */
    int rssi;
    bool clock_valid; /* system time looks like a real date */
} campus_net_status_t;

#define CAMPUS_SURVEY_MAX_APS 32
typedef struct {
    uint8_t primary;
    int8_t second; /* +1 above, -1 below, 0 for 20 MHz */
    int8_t rssi;
} campus_survey_ap_t;

typedef struct {
    uint8_t channel, home, count;
    bool in_progress, ok; /* start notification, then the result (ok can be false) */
    campus_survey_ap_t ap[CAMPUS_SURVEY_MAX_APS];
} campus_survey_t;

typedef struct {
    /* Called from the campus task and the Wi-Fi event task. Keep it short. */
    void (*on_status)(const campus_net_status_t *status);
    /*
     * Extra serial commands. Return true if handled (print "@sysu ..." lines
     * yourself); the campus code prints the final "@sysu done".
     */
    bool (*on_command)(char *line);
    /* Extension firmware only. Invoked after Wi-Fi and NVS init, before Wi-Fi starts. */
    bool (*init_softap)(void);
    /* Dashboard only. Runs on the campus task while still connected to the hotspot. */
    bool (*pause_hotspot_upstream)(void);
    bool (*route_switch_allowed)(void);
    /* Main board only. Both hooks run on the campus task. Channel 0 means paused. */
    void (*on_survey)(const campus_survey_t *survey);
    bool (*survey_allowed)(void);
} campus_net_hooks_t;

typedef enum {
    CAMPUS_ROUTE_IDLE, CAMPUS_ROUTE_PAUSING, CAMPUS_ROUTE_DIRECT, CAMPUS_ROUTE_HOTSPOT,
    CAMPUS_ROUTE_EXTENSION_UNAVAILABLE, CAMPUS_ROUTE_DIRECT_FAILED,
} campus_route_status_t;

typedef struct {
    uint64_t owner;
    bool stopped;
    bool pending;
} campus_upstream_hold_t;

/* How far the last connection check got. Order matches the "@sysu" stage names. */
typedef enum {
    CAMPUS_CHECK_IDLE,
    CAMPUS_CHECK_SCAN_ERROR,
    CAMPUS_CHECK_NO_AP,
    CAMPUS_CHECK_AP_SECURITY,
    CAMPUS_CHECK_NEEDS_SETUP,
    CAMPUS_CHECK_CLOCK,
    CAMPUS_CHECK_AUTH,
    CAMPUS_CHECK_DHCP,
    CAMPUS_CHECK_HTTPS,
    CAMPUS_CHECK_ONLINE,
} campus_check_stage_t;

typedef struct {
    bool valid;                 /* a check has finished since boot */
    campus_check_stage_t stage; /* where the last finished check stopped */
    int reason;                 /* Wi-Fi disconnect reason, 0 if none */
    int32_t error;              /* esp_err_t of the last check */
    bool got_ip;                /* the last check obtained an IPv4 address */
    bool connecting;            /* a check is running now */
    int retry_in_s;             /* seconds until the next automatic retry, -1 if none */
} campus_net_check_t;

/* Snapshot of the last finished connection check; safe from any task. */
void campus_net_last_check(campus_net_check_t *out);

/* Starts the USB serial driver and the campus task. Call once from app_main. */
void campus_net_start(const campus_net_hooks_t *hooks);

/* True once NVS partition "campus_nvs" is initialised (other modules store data there). */
bool campus_net_storage_ready(void);

bool campus_net_online(void);
bool campus_net_uses_hotspot(void);
bool campus_net_is_direct(void);
bool campus_net_has_hotspot(void);
bool campus_net_has_profile(void);
bool campus_net_copy_hotspot_password(char out[64]);
bool campus_net_request_route(bool direct);
bool campus_net_route_pending(void);
campus_route_status_t campus_net_route_status(void);
/* Renew the passive survey lease from any task. Zero cancels it. */
void campus_net_survey_keepalive(uint32_t ms);
bool campus_net_survey_requested(void);
/* Only from pause_hotspot_upstream, if changing the extension's STA mode dropped the AP link. */
bool campus_net_rejoin_hotspot(void);
/* Dashboard only. The extension stopped answering although the link looks up
 * (its access point came back within the beacon timeout and drops our frames).
 * Disconnects so the normal retry rejoins; false if nothing was dropped. */
bool campus_net_drop_hotspot_link(void);

/* Extension's campus task owns STA mode and the durable hold. owner is an AP
 * client's MAC encoded as an integer. UINT64_MAX is reserved for USB recovery. */
bool campus_net_request_hold(uint64_t owner, bool pause);
campus_upstream_hold_t campus_net_upstream_hold(void);

/* Blocks until online or timeout. Returns true if online. */
bool campus_net_wait_online(uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
