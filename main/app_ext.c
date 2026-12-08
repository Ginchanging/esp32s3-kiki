#include <inttypes.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include <time.h>

#include "app.h"
#include "app_ext_ota.h"
#include "campus_net.h"
#include "dash_ui.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "kiki_ext_protocol.h"
#include "kiki_ext_wifi_auth.h"
#include "kiki_peripherals.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"

static atomic_uint gateway;
static atomic_uint link_generation;
static atomic_uint replies, timeouts, max_rtt_ms;
static atomic_uint radar_gaps; /* polls that missed radar samples the extension no longer held */
static atomic_uint pending_sfx; /* one sound to send, with priority for a pending timer chime */
static atomic_uint sfx_sent;
static atomic_int volume_pct = -1; /* control center volume, -1 = not restored yet */
static atomic_bool volume_dirty;
static atomic_uint volume_sent;
static TaskHandle_t ext_task_handle;
static SemaphoreHandle_t handoff_lock;
static uint8_t main_mac[6];
static struct {
    uint32_t generation;
    uint64_t sampled_ms;
    uint32_t flags;
    uint8_t count;
    dash_wifi_client_t clients[DASH_WIFI_CLIENTS];
} wifi;

_Static_assert(DASH_WIFI_CLIENTS == KIKI_EXT_CLIENTS && DASH_WIFI_NAME == KIKI_EXT_HOSTNAME,
               "Wifi view must fit the extension's list");

void app_ext_set_gateway(uint32_t address)
{
    if (atomic_exchange(&gateway, address) != address) atomic_fetch_add(&link_generation, 1);
}

void app_ext_init(void)
{
    handoff_lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(handoff_lock ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_read_mac(main_mac, ESP_MAC_WIFI_STA));
}

int app_ext_open_gateway(void)
{
    uint32_t address = atomic_load(&gateway);
    if (!campus_net_uses_hotspot() || !campus_net_online() || address != inet_addr(KIKI_EXT_IP)) return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return -1;
    const struct sockaddr_in server = {.sin_family = AF_INET, .sin_port = htons(KIKI_EXT_PORT),
                                      .sin_addr.s_addr = address};
    if (connect(fd, (const struct sockaddr *)&server, sizeof(server)) == 0) return fd;
    close(fd);
    return -1;
}

static bool wifi_exchange(int fd, uint32_t cmd, const uint32_t challenge[2], kiki_ext_wifi_reply_t *out)
{
    if (fd < 0) return false;
    char password[64];
    if (!campus_net_copy_hotspot_password(password)) return false;
    kiki_ext_wifi_request_t req = {
        .magic = htonl(KIKI_EXT_WIFI_MAGIC), .nonce = esp_random(), .command = htonl(cmd),
    };
    if (challenge) memcpy(req.challenge, challenge, sizeof(req.challenge));
    const struct timeval wait = {.tv_usec = 200000};
    union { kiki_ext_wifi_reply_t reply; uint8_t bytes[sizeof(kiki_ext_wifi_reply_t) + 1]; } data;
    bool valid = kiki_ext_wifi_auth(password, &req, offsetof(kiki_ext_wifi_request_t, auth), req.auth, false) &&
                 setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) == 0 &&
                 send(fd, &req, sizeof(req), 0) == sizeof(req) &&
                 recv(fd, data.bytes, sizeof(data.bytes), 0) == sizeof(data.reply) &&
                 data.reply.magic == req.magic && data.reply.nonce == req.nonce &&
                 ntohl(data.reply.count) <= KIKI_EXT_CLIENTS &&
                 kiki_ext_wifi_auth(password, &data.reply, offsetof(kiki_ext_wifi_reply_t, auth),
                                    data.reply.auth, true);
    mbedtls_platform_zeroize(password, sizeof(password));
    if (valid) *out = data.reply;
    return valid;
}

static bool wifi_control(int fd, uint32_t cmd)
{
    kiki_ext_wifi_reply_t reply;
    if (!wifi_exchange(fd, KIKI_EXT_WIFI_CHALLENGE, NULL, &reply) ||
        !(ntohl(reply.flags) & KIKI_EXT_WIFI_ACCEPTED)) return false;
    uint32_t challenge[2];
    memcpy(challenge, reply.challenge, sizeof(challenge));
    return wifi_exchange(fd, cmd, challenge, &reply) && (ntohl(reply.flags) & KIKI_EXT_WIFI_ACCEPTED);
}

bool app_ext_pause_upstream(void)
{
    if (!atomic_load(&gateway)) return false;
    xSemaphoreTake(handoff_lock, portMAX_DELAY);
    bool sent = false, stopped = false, rejoined = false;
    const int64_t deadline = esp_timer_get_time() + 15000000;
    do {
        if (!atomic_load(&gateway) && !rejoined) {
            rejoined = true;
            if (!campus_net_rejoin_hotspot()) break;
        }
        int fd = app_ext_open_gateway();
        if (fd >= 0) {
            if (!sent) sent = wifi_control(fd, KIKI_EXT_WIFI_PAUSE);
            kiki_ext_wifi_reply_t reply;
            if (sent && wifi_exchange(fd, KIKI_EXT_WIFI_STATUS, NULL, &reply)) {
                const uint32_t confirmed = KIKI_EXT_WIFI_HELD | KIKI_EXT_WIFI_MINE | KIKI_EXT_WIFI_STOPPED;
                stopped = (ntohl(reply.flags) & confirmed) == confirmed;
            }
            close(fd);
        }
        if (!stopped) vTaskDelay(pdMS_TO_TICKS(200));
    } while (!stopped && esp_timer_get_time() < deadline);
    xSemaphoreGive(handoff_lock);
    return stopped;
}

static bool ota_idle(dash_ota_phase_t phase)
{
    return phase == DASH_OTA_IDLE || phase >= DASH_OTA_SUCCEEDED;
}

bool app_wifi_switch_allowed(void)
{
    dash_state_t *st = app_lock();
    bool allowed = ota_idle(st->ota.phase);
    app_unlock(false);
    return allowed;
}

bool app_wifi_request(bool direct)
{
    dash_state_t *st = app_lock();
    bool requested = ota_idle(st->ota.phase) && campus_net_request_route(direct);
    app_unlock(requested);
    return requested;
}

void app_wifi_get_status(dash_wifi_status_t *out)
{
    *out = (dash_wifi_status_t){
        .paired = campus_net_has_hotspot(), .have_profile = campus_net_has_profile(),
        .direct = campus_net_is_direct(), .online = campus_net_online(),
        .busy = campus_net_route_pending(),
    };
    switch (campus_net_route_status()) {
    case CAMPUS_ROUTE_PAUSING: out->phase = DASH_WIFI_PAUSING; break;
    case CAMPUS_ROUTE_DIRECT: out->phase = DASH_WIFI_CONNECTING_DIRECT; break;
    case CAMPUS_ROUTE_HOTSPOT: out->phase = DASH_WIFI_CONNECTING_HOTSPOT; break;
    case CAMPUS_ROUTE_EXTENSION_UNAVAILABLE: out->phase = DASH_WIFI_EXTENSION_UNAVAILABLE; break;
    case CAMPUS_ROUTE_DIRECT_FAILED: out->phase = DASH_WIFI_DIRECT_FAILED; break;
    default: break;
    }
    campus_net_check_t check;
    campus_net_last_check(&check);
    _Static_assert((int)DASH_WIFI_STAGE_ONLINE == (int)CAMPUS_CHECK_ONLINE, "stage order must match");
    out->check_valid = check.valid;
    out->check_timed_out = check.error == ESP_ERR_TIMEOUT;
    out->connecting = check.connecting;
    out->stage = (uint8_t)check.stage;
    out->reason = (int16_t)check.reason;
    out->retry_s = (int16_t)(check.retry_in_s > 9999 ? 9999 : check.retry_in_s);
    app_ext_ota_fill_status(out);
    if (!campus_net_uses_hotspot() || !atomic_load(&gateway)) return;
    app_lock();
    if (wifi.generation == atomic_load(&link_generation) && wifi.sampled_ms &&
        esp_timer_get_time() / 1000 - wifi.sampled_ms < 5500) {
        out->extension_known = true;
        out->upstream = wifi.flags & KIKI_EXT_WIFI_UPSTREAM;
        out->held = wifi.flags & KIKI_EXT_WIFI_HELD;
        out->held_by_main = wifi.flags & KIKI_EXT_WIFI_MINE;
        out->list_valid = wifi.flags & KIKI_EXT_WIFI_LIST;
        out->count = wifi.count;
        memcpy(out->clients, wifi.clients, sizeof(wifi.clients));
    }
    app_unlock(false);
}

/* ------------------------------------------------------------ hotspot alerts */

#define EXT_SILENT_MS 20000 /* rejoin the hotspot after this long without extension replies */
#define SEEN_MAX 24      /* devices remembered in NVS dash/wifi_seen */
#define NAME_WAIT_MS 10000 /* wait this long for a DHCP host name before alerting */
#define AWAY_QUIET_MS (60 * 60 * 1000)

typedef struct {
    uint8_t n;
    uint8_t mac[SEEN_MAX][6];
} seen_blob_t;

static struct {
    bool loaded, seeded;
    seen_blob_t seen;
    int64_t seen_ms[SEEN_MAX]; /* RAM only: picks which entry to forget when full */
    struct {
        uint8_t mac[6];
        int64_t since_ms; /* 0 = free */
    } pending[KIKI_EXT_CLIENTS];
    bool away_known;
    uint32_t away_count;
    struct {
        uint8_t mac[6];
        int64_t at_ms;
    } away_recent[4];
} alerts;

static int seen_index(const uint8_t mac[6])
{
    for (int i = 0; i < alerts.seen.n; ++i) {
        if (!memcmp(alerts.seen.mac[i], mac, 6)) return i;
    }
    return -1;
}

static void remember_seen(const uint8_t mac[6], int64_t now)
{
    int slot = alerts.seen.n;
    if (slot == SEEN_MAX) { /* forget the device not seen for longest (not seen since boot first) */
        slot = 0;
        for (int i = 1; i < SEEN_MAX; ++i) {
            if (alerts.seen_ms[i] < alerts.seen_ms[slot]) slot = i;
        }
    } else {
        ++alerts.seen.n;
    }
    memcpy(alerts.seen.mac[slot], mac, 6);
    alerts.seen_ms[slot] = now;
}

static void send_alert(bool away, const uint8_t mac[6], const char *name, unsigned count)
{
    char who[DASH_WIFI_NAME];
    if (name && name[0]) snprintf(who, sizeof(who), "%s", name);
    else snprintf(who, sizeof(who), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    static dash_muse_msg_t m; /* only the extension task alerts */
    dash_ui_hotspot_msg(away, who, count, time(NULL), &m);
    app_agent_arrived(&m, time(NULL)); /* mailbox + popup + Kiki + LED, like an agent push */
    printf("dash: hotspot alert=%s\n", away ? "away" : "new");
}

/* New devices (once each) and devices turned away from the main board's place. */
static void hotspot_alerts(const kiki_ext_wifi_reply_t *reply)
{
    const int64_t now = esp_timer_get_time() / 1000;
    const unsigned count = ntohl(reply->count);
    if (!alerts.loaded) {
        size_t n = sizeof(alerts.seen);
        alerts.seeded = app_nvs_get_blob("dash", "wifi_seen", &alerts.seen, &n) == ESP_OK &&
                        n == sizeof(alerts.seen) && alerts.seen.n <= SEEN_MAX;
        if (!alerts.seeded) memset(&alerts.seen, 0, sizeof(alerts.seen));
        alerts.loaded = true;
    }
    bool changed = false;
    for (unsigned i = 0; i < count && i < KIKI_EXT_CLIENTS; ++i) {
        const kiki_ext_client_t *c = &reply->clients[i];
        if (!memcmp(c->mac, main_mac, 6)) continue;
        int known = seen_index(c->mac);
        if (known >= 0) {
            alerts.seen_ms[known] = now;
            continue;
        }
        if (!alerts.seeded) { /* first list after this feature arrived: no alert flood */
            remember_seen(c->mac, now);
            changed = true;
            continue;
        }
        int slot = -1;
        for (int p = 0; p < KIKI_EXT_CLIENTS; ++p) {
            if (alerts.pending[p].since_ms && !memcmp(alerts.pending[p].mac, c->mac, 6)) slot = p;
        }
        if (slot < 0) {
            for (int p = 0; p < KIKI_EXT_CLIENTS && slot < 0; ++p) {
                if (!alerts.pending[p].since_ms) slot = p;
            }
            if (slot < 0) continue;
            memcpy(alerts.pending[slot].mac, c->mac, 6);
            alerts.pending[slot].since_ms = now;
        }
        char name[KIKI_EXT_HOSTNAME];
        size_t len = strnlen(c->name, sizeof(name) - 1);
        memcpy(name, c->name, len);
        name[len] = 0;
        if (name[0] || now - alerts.pending[slot].since_ms >= NAME_WAIT_MS) {
            alerts.pending[slot].since_ms = 0;
            remember_seen(c->mac, now);
            changed = true;
            send_alert(false, c->mac, name, count);
        }
    }
    /* A device that left before its alert keeps no pending slot. */
    for (int p = 0; p < KIKI_EXT_CLIENTS; ++p) {
        bool present = false;
        for (unsigned i = 0; i < count && i < KIKI_EXT_CLIENTS; ++i) {
            present |= !memcmp(reply->clients[i].mac, alerts.pending[p].mac, 6);
        }
        if (!present) alerts.pending[p].since_ms = 0;
    }
    if (!alerts.seeded || changed) {
        alerts.seeded = true;
        app_nvs_set_blob("dash", "wifi_seen", &alerts.seen, sizeof(alerts.seen));
    }

    const uint32_t away = ntohl(reply->away_count);
    if (alerts.away_known && away > alerts.away_count) {
        int slot = 0;
        bool quiet = false;
        for (int i = 0; i < 4; ++i) {
            if (!memcmp(alerts.away_recent[i].mac, reply->away_mac, 6) &&
                now - alerts.away_recent[i].at_ms < AWAY_QUIET_MS) quiet = true;
            if (alerts.away_recent[i].at_ms < alerts.away_recent[slot].at_ms) slot = i;
        }
        if (!quiet) {
            memcpy(alerts.away_recent[slot].mac, reply->away_mac, 6);
            alerts.away_recent[slot].at_ms = now;
            send_alert(true, reply->away_mac, NULL, count);
        }
    }
    alerts.away_known = true; /* a smaller count means the extension restarted: new baseline */
    alerts.away_count = away;
}

/* KEXI: which firmware the extension runs. Old firmware never answers. */
static void poll_info(bool sensor_ok)
{
    int fd = app_ext_open_gateway();
    if (fd < 0) return;
    const kiki_ext_request_t request = {
        .magic = htonl(KIKI_EXT_INFO_MAGIC), .nonce = esp_random(), .command = 0,
    };
    const struct timeval wait = {.tv_usec = 300000};
    static union { kiki_ext_info_t info; uint8_t bytes[sizeof(kiki_ext_info_t) + 1]; } data;
    bool ok = setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) == 0 &&
              send(fd, &request, sizeof(request), 0) == sizeof(request);
    bool answered = false;
    for (int tries = 0; ok && !answered && tries < 3; ++tries) {
        int n = recv(fd, data.bytes, sizeof(data.bytes), 0);
        if (n < 0) break;
        answered = n == sizeof(data.info) && data.info.magic == request.magic &&
                   data.info.nonce == request.nonce && ntohl(data.info.info_version) >= 1;
    }
    close(fd);
    app_ext_ota_note_info(answered ? &data.info : NULL, sensor_ok);
}

static void poll_wifi(void)
{
    if (campus_net_route_pending()) return;
    unsigned generation = atomic_load(&link_generation);
    int fd = app_ext_open_gateway();
    if (fd < 0) return;
    static kiki_ext_wifi_reply_t reply; /* only the extension task polls; keeps 400 B off its stack */
    if (wifi_exchange(fd, KIKI_EXT_WIFI_STATUS, NULL, &reply) &&
        generation == atomic_load(&link_generation)) {
        uint32_t flags = ntohl(reply.flags);
        app_lock();
        wifi.generation = generation;
        wifi.sampled_ms = esp_timer_get_time() / 1000;
        wifi.flags = flags;
        wifi.count = (uint8_t)ntohl(reply.count);
        for (unsigned i = 0; i < wifi.count; ++i) {
            dash_wifi_client_t *client = &wifi.clients[i];
            memcpy(client->mac, reply.clients[i].mac, sizeof(client->mac));
            client->is_main = !memcmp(client->mac, main_mac, sizeof(main_mac));
            size_t len = strnlen(reply.clients[i].name, sizeof(client->name) - 1);
            memcpy(client->name, reply.clients[i].name, len);
            client->name[len] = 0;
            if (client->is_main && i) {
                /* Keep the main board's row on top; the station order is arbitrary. */
                dash_wifi_client_t first = wifi.clients[0];
                wifi.clients[0] = *client;
                *client = first;
            }
        }
        app_unlock(false);
        if (flags & KIKI_EXT_WIFI_LIST) hotspot_alerts(&reply);
        if ((flags & KIKI_EXT_WIFI_MINE) && xSemaphoreTake(handoff_lock, 0) == pdTRUE) {
            if (!campus_net_route_pending() && generation == atomic_load(&link_generation)) {
                wifi_control(fd, KIKI_EXT_WIFI_RESUME);
            }
            xSemaphoreGive(handoff_lock);
        }
    }
    close(fd);
}

static bool exchange(int fd, uint32_t command, unsigned wait_ms, kiki_ext_reply_t *reply)
{
    struct timeval wait = {.tv_sec = wait_ms / 1000, .tv_usec = (wait_ms % 1000) * 1000};
    const kiki_ext_request_t request = {
        .magic = htonl(KIKI_EXT_MAGIC), .nonce = esp_random(), .command = htonl(command),
    };
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) != 0 ||
        send(fd, &request, sizeof(request), 0) != sizeof(request)) return false;

    union { kiki_ext_reply_t reply; uint8_t bytes[sizeof(kiki_ext_reply_t) + 1]; } data;
    if (recv(fd, data.bytes, sizeof(data.bytes), 0) != sizeof(*reply) ||
        data.reply.magic != request.magic || data.reply.nonce != request.nonce ||
        ntohl(data.reply.radar_count) > KIKI_EXT_RADAR_HISTORY) return false;
    *reply = data.reply;
    return true;
}

typedef struct {
    uint32_t boot, last_seq;
    uint64_t last_radar_ms;
    bool seen;
} ext_reports_t;

static uint64_t sample_at(uint64_t midpoint, uint32_t age)
{
    return midpoint > age ? midpoint - age : 1;
}

static void consume_reply(ext_reports_t *reports, const kiki_ext_reply_t *reply,
                          uint64_t midpoint, unsigned rtt)
{
    uint32_t boot = ntohl(reply->boot_id);
    if (!reports->seen || reports->boot != boot) {
        atomic_store(&volume_dirty, true); /* a (re)started extension is back at its default */
        /* A restarted extension numbers its samples afresh. The stay itself survives:
         * the desk timer ends it only after DASH_SIT_LEAVE_MS without a seated reading. */
        *reports = (ext_reports_t){.boot = boot, .seen = true};
    }
    uint32_t age = ntohl(reply->temp_age_ms);
    int32_t temp = (int32_t)ntohl(reply->temp_centi);
    uint32_t humidity = ntohl(reply->humidity_centi);
    uint64_t at = age < KIKI_TEMP_STALE_MS - rtt && temp >= -4500 && temp <= 13000 &&
                  humidity <= 10000 ? sample_at(midpoint, age) : 0;
    app_sensor_remote_sample(at, temp / 100.0f, humidity / 100.0f);
    uint32_t baud = ntohl(reply->radar_baud);
    if (baud != DASH_LD2402_BAUD && baud != DASH_LD2402_LEGACY_BAUD) return;
    for (uint32_t i = 0; i < ntohl(reply->radar_count); ++i) {
        const kiki_ext_radar_t *sample = &reply->radar[i];
        uint32_t seq = ntohl(sample->seq), cm = ntohl(sample->distance_cm);
        age = ntohl(sample->age_ms);
        if (cm > DASH_LD2402_MAX_CM || age >= DASH_SIT_STALE_MS - rtt ||
            (reports->last_radar_ms && (int32_t)(seq - reports->last_seq) <= 0)) continue;
        if (reports->last_radar_ms && seq != reports->last_seq + 1) {
            /* More samples were lost than the extension retains (a brief hotspot stall).
             * Missing readings only leave a gap in time; they are not evidence of leaving. */
            atomic_fetch_add(&radar_gaps, 1);
        }
        at = sample_at(midpoint, age);
        if (at < reports->last_radar_ms) at = reports->last_radar_ms;
        reports->last_seq = seq;
        reports->last_radar_ms = at;
        app_sit_remote_report((int)baud, at, (int)cm);
    }
}

void app_ext_wake(void)
{
    if (ext_task_handle) xTaskNotifyGive(ext_task_handle);
}

void app_ext_play_sfx(int sfx)
{
    if (sfx <= DASH_SFX_NONE || sfx >= DASH_SFX_COUNT || !ext_task_handle) return;
    if (sfx == DASH_SFX_POMO_DONE) app_player_chime(); /* the extension pauses a record for it too */
    unsigned pending = atomic_load(&pending_sfx);
    do {
        if (pending == DASH_SFX_POMO_DONE && sfx != DASH_SFX_POMO_DONE) return;
    } while (!atomic_compare_exchange_weak(&pending_sfx, &pending, (unsigned)sfx));
    xTaskNotifyGive(ext_task_handle);
}

void app_ext_set_volume(int pct)
{
    pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    atomic_store(&volume_pct, pct);
    atomic_store(&volume_dirty, true);
    if (ext_task_handle) xTaskNotifyGive(ext_task_handle);
}

/* One-way like a sound; sent before one, so a preview tick already plays at the new level. */
static void send_volume(int fd)
{
    int pct = atomic_load(&volume_pct);
    if (fd < 0 || pct < 0 || !atomic_exchange(&volume_dirty, false)) return;
    const kiki_ext_request_t request = {
        .magic = htonl(KIKI_EXT_MAGIC), .nonce = esp_random(),
        .command = htonl(KIKI_EXT_VOLUME + (unsigned)pct / KIKI_EXT_VOLUME_STEP),
    };
    if (send(fd, &request, sizeof(request), MSG_DONTWAIT) == sizeof(request)) atomic_fetch_add(&volume_sent, 1);
    else atomic_store(&volume_dirty, true);
}

/* Fire and forget on the poll socket: the extension never answers a sound. */
static void send_sfx(int fd)
{
    unsigned sfx = atomic_exchange(&pending_sfx, 0);
    if (!sfx || fd < 0) return;
    const kiki_ext_request_t request = {
        .magic = htonl(KIKI_EXT_MAGIC), .nonce = esp_random(), .command = htonl(KIKI_EXT_SFX + sfx),
    };
    if (send(fd, &request, sizeof(request), MSG_DONTWAIT) == sizeof(request)) atomic_fetch_add(&sfx_sent, 1);
}

void app_ext_task(void *arg)
{
    bool remote = false;
    ext_reports_t reports = {0};
    int fd = -1;
    uint64_t next_wifi = 0, next_info = 0, last_reply_ms = 0, link_up_ms = 0, next_cycle = 0, next_volume = 0;
    unsigned generation = 0, replies_seen = 0;
    bool info_linked = false, speaker = false;
    ext_task_handle = xTaskGetCurrentTaskHandle();
    for (;;) {
        /* Sounds go out as soon as they are asked for; the 200 ms poll cycle keeps its pace. */
        send_volume(fd);
        send_sfx(fd);
        app_player_ext_tick(false, remote && atomic_load(&gateway) && campus_net_online() && !campus_net_route_pending(),
                            speaker);
        uint64_t cycle_now = esp_timer_get_time() / 1000;
        if (cycle_now < next_cycle) {
            TickType_t wait = pdMS_TO_TICKS(next_cycle - cycle_now);
            ulTaskNotifyTake(pdTRUE, wait ? wait : 1);
            continue;
        }
        if (generation != atomic_load(&link_generation)) {
            generation = atomic_load(&link_generation);
            next_wifi = 0;
            if (fd >= 0) close(fd);
            fd = -1;
        }
        bool selected = campus_net_uses_hotspot();
        if (remote != selected) {
            remote = selected;
            reports = (ext_reports_t){0};
            app_sit_source_reset(remote);
            app_sensor_remote_reset();
            atomic_store(&replies, 0);
            atomic_store(&timeouts, 0);
            atomic_store(&max_rtt_ms, 0);
            atomic_store(&radar_gaps, 0);
        }
        if (!remote || !campus_net_online() || !atomic_load(&gateway)) {
            if (fd >= 0) close(fd);
            fd = -1;
        } else if (fd < 0) {
            fd = app_ext_open_gateway();
        }
        if (fd >= 0) {
            uint64_t sent = esp_timer_get_time() / 1000;
            kiki_ext_reply_t reply;
            bool ok = exchange(fd, KIKI_EXT_POLL, 125, &reply);
            uint64_t elapsed = esp_timer_get_time() / 1000 - sent;
            if (ok && elapsed <= 250 && campus_net_online() && atomic_load(&gateway)) {
                unsigned rtt = (unsigned)elapsed;
                consume_reply(&reports, &reply, sent + rtt / 2, rtt);
                atomic_fetch_add(&replies, 1);
                if (rtt > atomic_load(&max_rtt_ms)) atomic_store(&max_rtt_ms, rtt);
            } else {
                atomic_fetch_add(&timeouts, 1);
                close(fd);
                fd = -1;
            }
        }
        uint64_t now = esp_timer_get_time() / 1000;
        if (fd >= 0 && atomic_load(&replies) != replies_seen) {
            replies_seen = atomic_load(&replies);
            last_reply_ms = now;
        }
        if (fd >= 0 && now >= next_volume) { /* one-way, so repeat it in case a packet was lost */
            next_volume = now + 5000;
            atomic_store(&volume_dirty, true);
        }
        bool heard_recently = remote && last_reply_ms && now - last_reply_ms < 3000;
        if (heard_recently != speaker) { /* the control center's speaker line */
            speaker = heard_recently;
            app_lock()->ext_link = speaker;
            app_unlock(true);
        }
        if (remote && atomic_load(&gateway) && now >= next_wifi) {
            next_wifi = now + 2000;
            poll_wifi();
        }
        if (remote && atomic_load(&gateway) && campus_net_online() && !campus_net_route_pending() &&
            now >= next_info) {
            next_info = now + (app_ext_ota_waiting() ? 2000 : 5000);
            poll_info(last_reply_ms && now - last_reply_ms < 3000);
        } else if (!remote || !atomic_load(&gateway)) {
            if (info_linked) app_ext_ota_link_lost();
            info_linked = false;
            last_reply_ms = 0;
        }
        if (remote && atomic_load(&gateway)) info_linked = true;
        /* Watchdog: the extension answers sensor polls every 200 ms. Silence while the
         * link looks up means a stale association; rejoin instead of staying cut off. */
        const bool linked = remote && campus_net_online() && atomic_load(&gateway) && !campus_net_route_pending();
        if (!linked) link_up_ms = 0;
        else if (!link_up_ms) link_up_ms = now;
        const uint64_t heard = last_reply_ms > link_up_ms ? last_reply_ms : link_up_ms;
        if (linked && now - heard > EXT_SILENT_MS && campus_net_drop_hotspot_link()) {
            printf("dash: extension silent for %u s, rejoining its hotspot\n", (unsigned)((now - heard) / 1000));
            link_up_ms = 0;
        }
        if (remote) app_sensor_remote_poll(esp_timer_get_time() / 1000);
        app_player_ext_tick(true, remote && atomic_load(&gateway) && campus_net_online() && !campus_net_route_pending(),
                            speaker);
        next_cycle = esp_timer_get_time() / 1000 + 200; /* as before: 200 ms after the work */
    }
}

bool app_ext_command(const char *line)
{
    if (!strcmp(line, "EXT STATUS")) {
        dash_wifi_status_t status;
        app_wifi_get_status(&status);
        printf(CAMPUS_USB_PREFIX "ext role=dashboard selected=%d connected=%d direct=%d paired=%d phase=%d "
               "clients_valid=%d clients=%u upstream=%d replies=%u timeouts=%u max_rtt_ms=%u "
               "radar_gaps=%u sfx_sent=%u volume=%d volume_sent=%u\n",
               campus_net_uses_hotspot(), status.online, status.direct, status.paired, status.phase,
               status.list_valid, (unsigned)status.count, status.upstream,
               atomic_load(&replies), atomic_load(&timeouts), atomic_load(&max_rtt_ms),
               atomic_load(&radar_gaps), atomic_load(&sfx_sent), atomic_load(&volume_pct),
               atomic_load(&volume_sent));
        app_ext_ota_print_status(CAMPUS_USB_PREFIX);
        app_player_print_status(CAMPUS_USB_PREFIX);
        app_sensor_print_status(CAMPUS_USB_PREFIX);
        app_sit_print_status(CAMPUS_USB_PREFIX);
    } else if (!strcmp(line, "EXT TONE")) {
        int fd = app_ext_open_gateway();
        kiki_ext_reply_t reply;
        esp_err_t err = ESP_ERR_INVALID_STATE;
        if (fd >= 0) {
            err = exchange(fd, KIKI_EXT_TONE, 1500, &reply) ? (esp_err_t)ntohl(reply.result) : ESP_ERR_TIMEOUT;
            close(fd);
        }
        printf(CAMPUS_USB_PREFIX "ext_tone ok=%d err=%s\n", err == ESP_OK, esp_err_to_name(err));
    } else if (!strncmp(line, "EXT SFX ", 8)) {
        int sfx = atoi(line + 8);
        bool ok = sfx > DASH_SFX_NONE && sfx < DASH_SFX_COUNT && campus_net_uses_hotspot();
        if (ok) app_ext_play_sfx(sfx);
        printf(CAMPUS_USB_PREFIX "ext_sfx queued=%d id=%d\n", ok, sfx);
    } else if (!strcmp(line, "EXT SONG")) {
        int fd = app_ext_open_gateway();
        kiki_ext_reply_t reply;
        esp_err_t err = ESP_ERR_INVALID_STATE;
        if (fd >= 0) {
            err = exchange(fd, KIKI_EXT_SONG, 1500, &reply) ? (esp_err_t)ntohl(reply.result) : ESP_ERR_TIMEOUT;
            close(fd);
        }
        printf(CAMPUS_USB_PREFIX "ext_song ok=%d err=%s\n", err == ESP_OK, esp_err_to_name(err));
    } else {
        return false;
    }
    return true;
}
