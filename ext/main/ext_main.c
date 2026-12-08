#include <inttypes.h>
#include <errno.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "campus_net.h"
#include "dash_sit.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "ext_audio.h"
#include "ext_music.h"
#include "ext_ota.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "kiki_ext_protocol.h"
#include "kiki_ext_wifi_auth.h"
#include "kiki_peripherals.h"
#include "lwip/sockets.h"
#include "nvs.h"

#define PREFIX CAMPUS_USB_PREFIX

_Static_assert(KIKI_EXT_SFX_LAST == KIKI_EXT_SFX + DASH_SFX_COUNT - 1,
               "KEX1 sound command range must match the sound IDs");

typedef struct {
    uint64_t at_ms;
    uint32_t seq;
    unsigned cm;
} radar_sample_t;

static SemaphoreHandle_t lock;
static esp_netif_t *ap, *station;
static char ssid[14];
static char wifi_password[64];
static kiki_ext_client_t dhcp_names[KIKI_EXT_CLIENTS];
static uint64_t main_owner; /* learned main-board STA MAC, 0 = not yet known */
static atomic_uint turned_away;
static uint8_t away_mac[6]; /* last device turned away, under lock */
static atomic_bool main_contact; /* an authenticated main-board request since boot */
static struct {
    uint64_t owner, expires_ms;
    uint32_t value[2];
} wifi_challenge;
static uint32_t boot_id;
static atomic_bool listener_ready;
static atomic_int listener_error;
static atomic_uint local_replies;
static bool stopped_reported;
static struct {
    uint64_t temp_ms;
    int temp_centi, humidity_centi;
    uint32_t radar_seq;
    radar_sample_t radar[KIKI_EXT_RADAR_HISTORY];
    unsigned radar_used;
    int baud;
    bool routing, overlap;
} state;

static uint64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static uint64_t mac_owner(const uint8_t mac[6])
{
    uint64_t owner = 0;
    for (int i = 0; i < 6; ++i) owner = (owner << 8) | mac[i];
    return owner;
}

static void client_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (base == IP_EVENT) {
        const ip_event_assigned_ip_to_client_t *got = data;
        if (got->esp_netif == ap) {
            kiki_ext_client_t *slot = NULL;
            for (int i = 0; i < KIKI_EXT_CLIENTS; ++i) {
                if (!memcmp(dhcp_names[i].mac, got->mac, 6)) {
                    slot = &dhcp_names[i];
                    break;
                }
                if (!slot && !mac_owner(dhcp_names[i].mac)) slot = &dhcp_names[i];
            }
            if (slot) {
                memcpy(slot->mac, got->mac, 6);
                strlcpy(slot->name, got->hostname, sizeof(slot->name));
            }
        }
    } else {
        const wifi_event_ap_stadisconnected_t *left = data;
        for (int i = 0; i < KIKI_EXT_CLIENTS; ++i) {
            if (!memcmp(dhcp_names[i].mac, left->mac, 6)) dhcp_names[i] = (kiki_ext_client_t){0};
        }
    }
    xSemaphoreGive(lock);
}

/* softAP admits KIKI_EXT_CLIENTS stations. Once the main board is known, any
 * other device that would take its place is sent away right after joining. */
static void admit_client(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const wifi_event_ap_staconnected_t *joined = data;
    static wifi_sta_list_t stations; /* only the event loop task runs this */
    xSemaphoreTake(lock, portMAX_DELAY);
    const uint64_t reserved = main_owner;
    xSemaphoreGive(lock);
    const uint64_t newcomer = mac_owner(joined->mac);
    if (!reserved || newcomer == reserved || esp_wifi_ap_get_sta_list(&stations) != ESP_OK) return;
    int others = 0;
    bool listed = false;
    for (int i = 0; i < stations.num; ++i) {
        const uint64_t mac = mac_owner(stations.sta[i].mac);
        listed |= mac == newcomer;
        others += mac != reserved;
    }
    if (!listed) ++others;
    if (others < KIKI_EXT_CLIENTS) return;
    esp_wifi_deauth_sta(joined->aid);
    xSemaphoreTake(lock, portMAX_DELAY);
    memcpy(away_mac, joined->mac, sizeof(away_mac));
    atomic_fetch_add(&turned_away, 1);
    xSemaphoreGive(lock);
}

/* Only the main board signs Wi-Fi requests with the hotspot password. Keep its
 * MAC across restarts so its place is held before it reconnects. */
static void remember_main(uint64_t owner)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool changed = owner && owner != main_owner;
    if (changed) main_owner = owner;
    xSemaphoreGive(lock);
    if (!changed) return;
    nvs_handle_t settings;
    esp_err_t err = nvs_open_from_partition(CAMPUS_NVS_PARTITION, "dash", NVS_READWRITE, &settings);
    if (err == ESP_OK) {
        err = nvs_set_u64(settings, "ext_main", owner);
        if (err == ESP_OK) err = nvs_commit(settings);
        nvs_close(settings);
    }
    printf(PREFIX "ext_main learned=1 saved=%d err=%s\n", err == ESP_OK, esp_err_to_name(err));
}

static uint64_t wifi_clients(kiki_ext_wifi_reply_t *reply, uint32_t from, uint32_t *flags)
{
    wifi_sta_list_t stations;
    if (esp_wifi_ap_get_sta_list(&stations) != ESP_OK || stations.num > KIKI_EXT_CLIENTS) return 0;
    *flags |= KIKI_EXT_WIFI_LIST;
    reply->count = htonl(stations.num);
    if (!stations.num) return 0;

    esp_netif_pair_mac_ip_t pairs[KIKI_EXT_CLIENTS] = {0};
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < stations.num; ++i) {
        const uint8_t *mac = stations.sta[i].mac;
        memcpy(reply->clients[i].mac, mac, 6);
        memcpy(pairs[i].mac, mac, 6);
        for (int j = 0; j < KIKI_EXT_CLIENTS; ++j) {
            if (!memcmp(dhcp_names[j].mac, mac, 6)) {
                strlcpy(reply->clients[i].name, dhcp_names[j].name, KIKI_EXT_HOSTNAME);
                break;
            }
        }
    }
    xSemaphoreGive(lock);
    if (esp_netif_dhcps_get_clients_by_mac(ap, stations.num, pairs) != ESP_OK) return 0;
    for (int i = 0; i < stations.num; ++i) {
        if (pairs[i].ip.addr == from) return mac_owner(pairs[i].mac);
    }
    return 0;
}

static bool reply_wifi(kiki_ext_wifi_request_t *request, uint32_t from, kiki_ext_wifi_reply_t *reply)
{
    if (ntohl(request->magic) != KIKI_EXT_WIFI_MAGIC ||
        !kiki_ext_wifi_auth(wifi_password, request, offsetof(kiki_ext_wifi_request_t, auth),
                           request->auth, true)) return false;
    uint32_t cmd = ntohl(request->command);
    if (cmd < KIKI_EXT_WIFI_STATUS || cmd > KIKI_EXT_WIFI_RESUME) return false;

    *reply = (kiki_ext_wifi_reply_t){.magic = request->magic, .nonce = request->nonce};
    uint32_t flags = 0;
    uint64_t owner = wifi_clients(reply, from, &flags);
    remember_main(owner);
    if (cmd == KIKI_EXT_WIFI_CHALLENGE && owner) {
        wifi_challenge.owner = owner;
        wifi_challenge.expires_ms = now_ms() + 5000;
        esp_fill_random(wifi_challenge.value, sizeof(wifi_challenge.value));
        memcpy(reply->challenge, wifi_challenge.value, sizeof(reply->challenge));
        flags |= KIKI_EXT_WIFI_ACCEPTED;
    } else if ((cmd == KIKI_EXT_WIFI_PAUSE || cmd == KIKI_EXT_WIFI_RESUME) &&
               owner && owner == wifi_challenge.owner && now_ms() < wifi_challenge.expires_ms &&
               !memcmp(request->challenge, wifi_challenge.value, sizeof(request->challenge))) {
        wifi_challenge.owner = 0;
        if (campus_net_request_hold(owner, cmd == KIKI_EXT_WIFI_PAUSE)) flags |= KIKI_EXT_WIFI_ACCEPTED;
    }
    if (owner) atomic_store(&main_contact, true);
    campus_upstream_hold_t hold = campus_net_upstream_hold();
    xSemaphoreTake(lock, portMAX_DELAY);
    bool routing = state.routing;
    memcpy(reply->away_mac, away_mac, sizeof(reply->away_mac));
    reply->away_count = htonl(atomic_load(&turned_away));
    xSemaphoreGive(lock);
    if (campus_net_online()) flags |= KIKI_EXT_WIFI_UPSTREAM;
    if (hold.owner) flags |= KIKI_EXT_WIFI_HELD;
    if (owner && owner == hold.owner) flags |= KIKI_EXT_WIFI_MINE;
    bool stopped = hold.stopped && !hold.pending && !routing && !campus_net_online();
    if (stopped) flags |= KIKI_EXT_WIFI_STOPPED;
    if (stopped && !stopped_reported) printf(PREFIX "ext_upstream held=1 stopped=1\n");
    stopped_reported = stopped;
    reply->flags = htonl(flags);
    return kiki_ext_wifi_auth(wifi_password, reply, offsetof(kiki_ext_wifi_reply_t, auth),
                             reply->auth, false);
}

static void sensor_report(esp_err_t err, uint8_t addr, unsigned failures, uint64_t now,
                          float temp, float humidity)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    if (err == ESP_OK) {
        state.temp_ms = now;
        state.temp_centi = (int)(temp * 100.0f);
        state.humidity_centi = (int)(humidity * 100.0f);
    } else if (failures >= 3) {
        state.temp_ms = 0;
    }
    xSemaphoreGive(lock);
}

static void radar_report(esp_err_t err, int baud, uint64_t now, int cm)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    state.baud = baud;
    if (err != ESP_OK) state.radar_used = 0;
    if (cm >= 0) {
        uint32_t seq = ++state.radar_seq;
        state.radar[(seq - 1) % KIKI_EXT_RADAR_HISTORY] =
            (radar_sample_t){.at_ms = now, .seq = seq, .cm = cm};
        if (state.radar_used < KIKI_EXT_RADAR_HISTORY) ++state.radar_used;
    }
    xSemaphoreGive(lock);
}

static bool offer_dns(esp_netif_dns_info_t *dns)
{
    /* ESP-IDF's DHCP server offers one upstream DNS resolver. */
    uint8_t offer = 2;
    if (esp_netif_dhcps_stop(ap) != ESP_OK) return false;
    esp_err_t err = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                                           &offer, sizeof(offer));
    if (err == ESP_OK) err = esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, dns);
    if (esp_netif_dhcps_start(ap) != ESP_OK || err != ESP_OK) return false;
    /* Existing leases need a new DNS option only when the upstream DNS changes. */
    esp_wifi_deauth_sta(0);
    return true;
}

static void router_task(void *arg)
{
    uint32_t offered_dns = 0;
    bool routing = false;
    for (;;) {
        esp_netif_ip_info_t up;
        const bool online = campus_net_online() &&
                            esp_netif_get_ip_info(station, &up) == ESP_OK && up.ip.addr;
        const uint32_t local = inet_addr(KIKI_EXT_IP);
        const uint32_t netmask = inet_addr("255.255.255.0");
        /* Two connected IPv4 subnets overlap when their common prefix matches. */
        const uint32_t common = online ? up.netmask.addr & netmask : 0;
        bool overlap = online && (local & common) == (up.ip.addr & common);
        bool forward = online && !overlap;
        if (forward) {
            esp_netif_set_default_netif(station);
            esp_netif_dns_info_t dns = {0};
            if (esp_netif_get_dns_info(station, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK &&
                dns.ip.type == ESP_IPADDR_TYPE_V4 && dns.ip.u_addr.ip4.addr &&
                dns.ip.u_addr.ip4.addr != offered_dns && offer_dns(&dns)) {
                offered_dns = dns.ip.u_addr.ip4.addr;
            }
        }
        if (forward != routing) {
            esp_err_t err = forward ? esp_netif_napt_enable(ap) : esp_netif_napt_disable(ap);
            if (err == ESP_OK) routing = forward;
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        state.routing = routing;
        state.overlap = overlap;
        xSemaphoreGive(lock);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void fill_reply(kiki_ext_reply_t *reply)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    uint64_t now = now_ms();
    reply->boot_id = htonl(boot_id);
    reply->uptime_ms = htonl((uint32_t)now);
    reply->temp_age_ms = htonl(state.temp_ms && now - state.temp_ms < KIKI_TEMP_STALE_MS ?
                               (uint32_t)(now - state.temp_ms) : KIKI_EXT_NO_SAMPLE);
    reply->temp_centi = htonl((uint32_t)state.temp_centi);
    reply->humidity_centi = htonl((uint32_t)state.humidity_centi);
    reply->radar_baud = htonl(state.baud);
    unsigned count = 0;
    for (unsigned i = state.radar_used; i > 0; --i) {
        const radar_sample_t *sample = &state.radar[(state.radar_seq - i) % KIKI_EXT_RADAR_HISTORY];
        uint64_t age = now - sample->at_ms;
        if (age >= DASH_SIT_STALE_MS) continue;
        reply->radar[count++] = (kiki_ext_radar_t){
            .seq = htonl(sample->seq), .age_ms = htonl(age), .distance_cm = htonl(sample->cm),
        };
    }
    reply->radar_count = htonl(count);
    xSemaphoreGive(lock);
}

static void serve(int fd)
{
    uint32_t last_tone = 0;
    uint64_t last_tone_ms = 0;
    esp_err_t tone_result = ESP_OK;
    for (;;) {
        /* Read an extra byte so oversized packets cannot look like requests. */
        union {
            kiki_ext_request_t request;
            kiki_ext_wifi_request_t wifi;
            uint8_t bytes[sizeof(kiki_ext_wifi_request_t) + 1];
        } in;
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int len = recvfrom(fd, in.bytes, sizeof(in.bytes), 0, (struct sockaddr *)&from, &from_len);
        if (len < 0) return;
        if (len == sizeof(in.wifi)) {
            kiki_ext_wifi_reply_t reply;
            if (reply_wifi(&in.wifi, from.sin_addr.s_addr, &reply)) {
                sendto(fd, &reply, sizeof(reply), 0, (struct sockaddr *)&from, from_len);
            }
            continue;
        }
        if (len == sizeof(in.request) && ntohl(in.request.magic) == KIKI_EXT_INFO_MAGIC) {
            kiki_ext_info_t info = {.magic = in.request.magic, .nonce = in.request.nonce};
            ext_ota_fill_info(&info, boot_id);
            sendto(fd, &info, sizeof(info), 0, (struct sockaddr *)&from, from_len);
            continue;
        }
        if (len == sizeof(in.request) && ntohl(in.request.magic) == KIKI_EXT_MUSIC_MAGIC) {
            kiki_ext_music_t music = {.magic = in.request.magic, .nonce = in.request.nonce};
            ext_music_command(ntohl(in.request.command), &music);
            sendto(fd, &music, sizeof(music), 0, (struct sockaddr *)&from, from_len);
            continue;
        }
        if (len != sizeof(in.request) || ntohl(in.request.magic) != KIKI_EXT_MAGIC) continue;
        uint32_t command = ntohl(in.request.command);
        if (command >= KIKI_EXT_SFX_FIRST && command <= KIKI_EXT_SFX_LAST) {
            ext_trigger_sfx((dash_sfx_t)(command - KIKI_EXT_SFX)); /* one-way: never answered */
            continue;
        }
        if (command >= KIKI_EXT_VOLUME && command <= KIKI_EXT_VOLUME_LAST) {
            ext_audio_set_volume((int)(command - KIKI_EXT_VOLUME)); /* one-way: never answered */
            continue;
        }
        if (command != KIKI_EXT_POLL && command != KIKI_EXT_TONE && command != KIKI_EXT_SONG) continue;
        kiki_ext_reply_t reply = {.magic = htonl(KIKI_EXT_MAGIC), .nonce = in.request.nonce};
        if (command == KIKI_EXT_TONE) {
            uint64_t now = now_ms();
            if (!last_tone_ms || now - last_tone_ms >= 1500) {
                last_tone = in.request.nonce;
                last_tone_ms = now;
                tone_result = ext_play_test_tone();
            }
            reply.result = htonl(in.request.nonce == last_tone ? tone_result : ESP_ERR_INVALID_STATE);
        }
        if (command == KIKI_EXT_SONG) reply.result = htonl(ext_start_song());
        fill_reply(&reply);
        if (sendto(fd, &reply, sizeof(reply), 0, (struct sockaddr *)&from, from_len) == sizeof(reply)) {
            atomic_fetch_add(&local_replies, 1);
        } else {
            atomic_store(&listener_error, errno);
        }
    }
}

static void local_task(void *arg)
{
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(KIKI_EXT_PORT),
                                  .sin_addr.s_addr = inet_addr(KIKI_EXT_IP)};
    for (;;) {
        /* The controller's default AP netif exists before lwIP adds it to its list.
         * Bind only once its own interface name and address are active. */
        if (!esp_netif_is_netif_up(ap)) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd >= 0) {
            struct ifreq iface = {0};
            if (esp_netif_get_netif_impl_name(ap, iface.ifr_name) == ESP_OK && iface.ifr_name[0] &&
                setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface)) == 0 &&
                bind(fd, (struct sockaddr *)&address, sizeof(address)) == 0) {
                atomic_store(&listener_ready, true);
                atomic_store(&listener_error, 0);
                serve(fd);
                atomic_store(&listener_ready, false);
            }
            atomic_store(&listener_error, errno);
            close(fd);
        } else {
            atomic_store(&listener_error, errno);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void clear_password(char *password, size_t size)
{
    volatile char *byte = password;
    while (size--) *byte++ = 0;
}

static bool init_softap(void)
{
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP));
    snprintf(ssid, sizeof(ssid), "Kiki-Ext-%02x%02x", mac[4], mac[5]);
    wifi_config_t config = {.ap = {.channel = 1, .max_connection = KIKI_EXT_CLIENTS,
        .authmode = WIFI_AUTH_WPA2_PSK, .pmf_cfg = {.capable = true}}};
    nvs_handle_t settings;
    if (nvs_open_from_partition(CAMPUS_NVS_PARTITION, "dash", NVS_READONLY, &settings) != ESP_OK) {
        return false;
    }
    size_t len = sizeof(config.ap.password);
    esp_err_t err = nvs_get_str(settings, "ext_ap", (char *)config.ap.password, &len);
    uint64_t learned = 0;
    if (nvs_get_u64(settings, "ext_main", &learned) == ESP_OK) main_owner = learned;
    nvs_close(settings);
    if (err != ESP_OK || len < 9 || len > 64) {
        clear_password((char *)config.ap.password, sizeof(config.ap.password));
        return false;
    }
    ap = esp_netif_create_default_wifi_ap();
    station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    ESP_ERROR_CHECK(ap && station ? ESP_OK : ESP_ERR_NO_MEM);
    const uint32_t ip = inet_addr(KIKI_EXT_IP);
    esp_netif_ip_info_t info = {.ip.addr = ip, .gw.addr = ip, .netmask.addr = inet_addr("255.255.255.0")};
    ESP_ERROR_CHECK(esp_netif_dhcps_stop(ap));
    ESP_ERROR_CHECK(esp_netif_set_ip_info(ap, &info));
    ESP_ERROR_CHECK(esp_netif_dhcps_start(ap));
    /* AP start raises the interface and starts its DHCP server. */
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    config.ap.ssid_len = strlen(ssid);
    memcpy(config.ap.ssid, ssid, config.ap.ssid_len);
    err = esp_wifi_set_config(WIFI_IF_AP, &config);
    if (err == ESP_OK) memcpy(wifi_password, config.ap.password, len);
    clear_password((char *)config.ap.password, sizeof(config.ap.password));
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT, client_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED, client_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED, admit_client, NULL));
    ESP_ERROR_CHECK(xTaskCreate(router_task, "router", 4096, NULL, 3, NULL) == pdPASS ?
                    ESP_OK : ESP_ERR_NO_MEM);
    ext_music_start(ap, wifi_password);
    ext_ota_start(ap, wifi_password);
    /* Wider Wi-Fi replies and the one-time NVS write for the learned main board. */
    ESP_ERROR_CHECK(xTaskCreate(local_task, "ext_local", 6144, NULL, 3, NULL) == pdPASS ?
                    ESP_OK : ESP_ERR_NO_MEM);
    return true;
}

static esp_err_t save_ap_password(const char *hex)
{
    size_t length = strlen(hex);
    if (length < 16 || length > 126 || length % 2 ||
        strspn(hex, "0123456789abcdef") != length) return ESP_ERR_INVALID_ARG;
    char pass[64] = {0};
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < length / 2; ++i) {
        unsigned ch;
        if (sscanf(hex + i * 2, "%2x", &ch) != 1 || ch < 32 || ch > 126) {
            err = ESP_ERR_INVALID_ARG;
            break;
        }
        pass[i] = (char)ch;
    }
    nvs_handle_t settings;
    if (err == ESP_OK) err = nvs_open_from_partition(CAMPUS_NVS_PARTITION, "dash", NVS_READWRITE, &settings);
    if (err == ESP_OK) {
        err = nvs_set_str(settings, "ext_ap", pass);
        if (err == ESP_OK) err = nvs_commit(settings);
        nvs_close(settings);
    }
    clear_password(pass, sizeof(pass));
    return err;
}

static bool command(char *line)
{
    if (!strcmp(line, "EXT STATUS")) {
        kiki_ext_reply_t snapshot = {0};
        fill_reply(&snapshot);
        wifi_sta_list_t clients = {0};
        if (ap) esp_wifi_ap_get_sta_list(&clients);
        xSemaphoreTake(lock, portMAX_DELAY);
        bool routing = state.routing, overlap = state.overlap;
        xSemaphoreGive(lock);
        campus_upstream_hold_t hold = campus_net_upstream_hold();
        xSemaphoreTake(lock, portMAX_DELAY);
        bool main_known = main_owner != 0;
        xSemaphoreGive(lock);
        printf(PREFIX "ext role=extension ssid=%s ap=%d clients=%d max=%d main=%d away=%u "
               "upstream=%d napt=%d overlap=%d ip=%s "
               "held=%d stopped=%d pending=%d "
               "temp_age_ms=%" PRIu32 " temp_centi=%" PRId32 " humidity_centi=%" PRIu32
               " radar_baud=%" PRIu32 " radar_cm=%d udp=%d udp_err=%d replies=%u volume=%d\n",
               ssid, ap != NULL, clients.num, KIKI_EXT_CLIENTS, main_known, atomic_load(&turned_away),
               campus_net_online(), routing, overlap, KIKI_EXT_IP,
               hold.owner != 0, hold.stopped && !routing && !campus_net_online(), hold.pending,
               ntohl(snapshot.temp_age_ms), (int32_t)ntohl(snapshot.temp_centi),
               ntohl(snapshot.humidity_centi), ntohl(snapshot.radar_baud),
               snapshot.radar_count ? (int)ntohl(snapshot.radar[ntohl(snapshot.radar_count) - 1].distance_cm) : -1,
               atomic_load(&listener_ready), atomic_load(&listener_error), atomic_load(&local_replies),
               ext_audio_volume() * KIKI_EXT_VOLUME_STEP);
        ext_music_print_status(PREFIX);
    } else if (!strcmp(line, "EXT UPSTREAM RESUME")) {
        bool queued = ap && campus_net_request_hold(UINT64_MAX, false);
        printf(PREFIX "ext_upstream queued=%d\n", queued);
    } else if (!strncmp(line, "EXT AP ", 7)) {
        esp_err_t err = save_ap_password(line + 7);
        printf(PREFIX "ext_ap saved=%d err=%s\n", err == ESP_OK, esp_err_to_name(err));
    } else if (!strcmp(line, "EXT REBOOT")) {
        printf(PREFIX "done\n");
        if (ap) esp_wifi_deauth_sta(0); /* see drop_clients() in ext_ota.c */
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    } else {
        return false;
    }
    return true;
}

/* A relayed image is kept once the hotspot serves the main board again and the
 * campus upstream works (unless no NetID is saved, as during provisioning). */
static bool relayed_image_healthy(void)
{
    return atomic_load(&listener_ready) && atomic_load(&main_contact) &&
           (campus_net_online() || !campus_net_has_profile());
}

void app_main(void)
{
    lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(lock ? ESP_OK : ESP_ERR_NO_MEM);
    boot_id = esp_random();
    static const campus_net_hooks_t hooks = {.init_softap = init_softap, .on_command = command};
    static const kiki_sensor_driver_t sensor = {.report = sensor_report};
    static const kiki_radar_driver_t radar = {.report = radar_report};
    campus_net_start(&hooks);
    ESP_ERROR_CHECK(xTaskCreate(kiki_sensor_task, "sht30", 3072, (void *)&sensor, 2, NULL) == pdPASS ?
                    ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(kiki_radar_task, "ld2402", 3072, (void *)&radar, 2, NULL) == pdPASS ?
                    ESP_OK : ESP_ERR_NO_MEM);
    while (!campus_net_storage_ready()) vTaskDelay(pdMS_TO_TICKS(100));
    ext_ota_boot(relayed_image_healthy);
}
