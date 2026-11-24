#include <inttypes.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "campus_net.h"
#include "dash_sit.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "ext_audio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "kiki_ext_protocol.h"
#include "kiki_peripherals.h"
#include "lwip/sockets.h"
#include "nvs.h"

#define PREFIX CAMPUS_USB_PREFIX

typedef struct {
    uint64_t at_ms;
    uint32_t seq;
    unsigned cm;
} radar_sample_t;

static SemaphoreHandle_t lock;
static esp_netif_t *ap, *station;
static char ssid[14];
static uint32_t boot_id;
static atomic_bool listener_ready;
static atomic_int listener_error;
static atomic_uint local_replies;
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
        union { kiki_ext_request_t request; uint8_t bytes[sizeof(kiki_ext_request_t) + 1]; } in;
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int len = recvfrom(fd, in.bytes, sizeof(in.bytes), 0, (struct sockaddr *)&from, &from_len);
        if (len < 0) return;
        if (len != sizeof(in.request) || ntohl(in.request.magic) != KIKI_EXT_MAGIC) continue;
        uint32_t command = ntohl(in.request.command);
        if (command != KIKI_EXT_POLL && command != KIKI_EXT_TONE) continue;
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
    wifi_config_t config = {.ap = {.channel = 1, .max_connection = 2,
        .authmode = WIFI_AUTH_WPA2_PSK, .pmf_cfg = {.capable = true}}};
    nvs_handle_t settings;
    if (nvs_open_from_partition(CAMPUS_NVS_PARTITION, "dash", NVS_READONLY, &settings) != ESP_OK) {
        return false;
    }
    size_t len = sizeof(config.ap.password);
    esp_err_t err = nvs_get_str(settings, "ext_ap", (char *)config.ap.password, &len);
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
    clear_password((char *)config.ap.password, sizeof(config.ap.password));
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(xTaskCreate(router_task, "router", 4096, NULL, 3, NULL) == pdPASS ?
                    ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(local_task, "ext_local", 4096, NULL, 3, NULL) == pdPASS ?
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
        printf(PREFIX "ext role=extension ssid=%s ap=%d clients=%d upstream=%d napt=%d overlap=%d ip=%s "
               "temp_age_ms=%" PRIu32 " temp_centi=%" PRId32 " humidity_centi=%" PRIu32
               " radar_baud=%" PRIu32 " radar_cm=%d udp=%d udp_err=%d replies=%u\n",
               ssid, ap != NULL, clients.num, campus_net_online(), routing, overlap, KIKI_EXT_IP,
               ntohl(snapshot.temp_age_ms), (int32_t)ntohl(snapshot.temp_centi),
               ntohl(snapshot.humidity_centi), ntohl(snapshot.radar_baud),
               snapshot.radar_count ? (int)ntohl(snapshot.radar[ntohl(snapshot.radar_count) - 1].distance_cm) : -1,
               atomic_load(&listener_ready), atomic_load(&listener_error), atomic_load(&local_replies));
    } else if (!strncmp(line, "EXT AP ", 7)) {
        esp_err_t err = save_ap_password(line + 7);
        printf(PREFIX "ext_ap saved=%d err=%s\n", err == ESP_OK, esp_err_to_name(err));
    } else if (!strcmp(line, "EXT REBOOT")) {
        printf(PREFIX "done\n");
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    } else {
        return false;
    }
    return true;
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
    /* Normal USB updates use pending verification. First-time provisioning can be offline. */
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t boot;
    if (esp_ota_get_state_partition(running, &boot) == ESP_OK && boot == ESP_OTA_IMG_PENDING_VERIFY) {
        while (!campus_net_storage_ready()) vTaskDelay(pdMS_TO_TICKS(100));
        ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
    }
}
