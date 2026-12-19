#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DASH_PROXY_MAX_TARGETS  6
#define DASH_PROXY_MAX_TRANSITS 6
#define DASH_PROXY_MAX_EVENTS   6
#define DASH_PROXY_HIST         60
#define DASH_PROXY_STALE_S      90

typedef enum {
    DASH_PROXY_WAIT = 0,
    DASH_PROXY_LIVE,
    DASH_PROXY_STALE,
    DASH_PROXY_ERROR,
    DASH_PROXY_DISABLED,
} dash_proxy_status_t;

typedef enum {
    DASH_PROXY_HEALTH_NONE = 0,
    DASH_PROXY_HEALTH_OK,
    DASH_PROXY_HEALTH_WARN,
    DASH_PROXY_HEALTH_FAIL,
} dash_proxy_health_t;

typedef enum {
    DASH_PTGT_FAIL = 0,
    DASH_PTGT_WARN,
    DASH_PTGT_OK,
} dash_proxy_tgt_state_t;

typedef enum {
    DASH_PEVK_OTHER = 0,
    DASH_PEVK_AWS_DOWN,
    DASH_PEVK_AWS_UP,
    DASH_PEVK_XRAY_DOWN,
    DASH_PEVK_XRAY_UP,
    DASH_PEVK_IP_DRIFT,
    DASH_PEVK_IP_OK,
    DASH_PEVK_LINK_DOWN,
    DASH_PEVK_LINK_UP,
    DASH_PEVK_AI_DOWN,
    DASH_PEVK_AI_UP,
    DASH_PEVK_TRANSIT_DOWN,
    DASH_PEVK_TRANSIT_UP,
} dash_proxy_ev_kind_t;

typedef struct {
    char name[16];
    bool is_stream;            /* false = AI, true = stream (AWS egress) */
    uint8_t state;             /* dash_proxy_tgt_state_t */
    int16_t code;              /* HTTP code, 0 if network error */
    uint16_t rtt_ms;           /* 0..60000 */
} dash_proxy_target_t;

typedef struct {
    char name[28];             /* UTF-8, rendered in zh16 */
    char region[6];            /* "HK", "TW", "JP", "SG" */
    bool ok;
    uint16_t rtt_ms;           /* 0 when unreachable */
    uint8_t ok_pct;            /* 0..100 */
} dash_proxy_transit_t;

typedef struct {
    int64_t id, at;
    uint8_t kind;              /* dash_proxy_ev_kind_t */
    uint8_t level;             /* 0=info/ok, 1=warn, 2=err */
    char detail[64];
} dash_proxy_event_t;

typedef struct {
    bool have, configured;
    int64_t generated_at;
    uint8_t health;            /* dash_proxy_health_t */
    int fetch_failures;
    /* Hub -> AWS direct 443 + REALITY fallback probe */
    int64_t probe_at;
    bool tcp_ok, tls_ok;
    uint16_t tcp_ms, tls_ms;
    int16_t tls_code;
    int rtt_hist_len;
    uint16_t rtt_hist[DASH_PROXY_HIST]; /* 0 = dropped/unreachable */
    /* AWS exit node */
    char aws_name[24];
    bool aws_online, aws_ever_reported;
    int64_t aws_reported_at;
    char expected_ip[40], exit_ip[40];
    bool ip_match, xray_ok, listen_443;
    int16_t xray_err;          /* -1 = unknown */
    uint16_t conns, peers;
    uint32_t rx_bps, tx_bps;
    uint32_t month_mb, quota_gb;
    float cpu_pct, mem_pct, disk_pct;
    int64_t uptime_s;
    /* Targets & Transits & Events */
    int target_count;
    dash_proxy_target_t targets[DASH_PROXY_MAX_TARGETS];
    int transit_count;
    dash_proxy_transit_t transits[DASH_PROXY_MAX_TRANSITS];
    int event_count;
    dash_proxy_event_t events[DASH_PROXY_MAX_EVENTS];
} dash_proxy_t;

typedef struct {
    bool baseline;
    int64_t last_id;
} dash_proxy_cursor_t;

void dash_proxy_init(dash_proxy_t *st);
/* Accepts either a raw /api/device/proxy object OR a fixture wrapper containing "proxy": {...}. Atomic on error. */
bool dash_proxy_parse(dash_proxy_t *st, const char *json, size_t len);
dash_proxy_status_t dash_proxy_status(const dash_proxy_t *st, int64_t now);
dash_proxy_health_t dash_proxy_health(const dash_proxy_t *st, int64_t now);
/* First valid snapshot sets baseline only (never replays old events after reboot). */
int dash_proxy_take_new(dash_proxy_cursor_t *c, const dash_proxy_t *st, int64_t now,
                        dash_proxy_event_t *out, int cap);
