#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "campus_net.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "kiki_ext_protocol.h"
#include "kiki_peripherals.h"
#include "lwip/sockets.h"

static atomic_uint gateway;
static atomic_uint replies, timeouts, max_rtt_ms;

void app_ext_set_gateway(uint32_t address)
{
    atomic_store(&gateway, address);
}

static int open_gateway(void)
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
        *reports = (ext_reports_t){.boot = boot, .seen = true};
        app_sit_source_reset(true);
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
            /* More samples were lost than the extension could retain. */
            app_sit_source_reset(true);
            reports->last_radar_ms = 0;
        }
        at = sample_at(midpoint, age);
        if (at < reports->last_radar_ms) at = reports->last_radar_ms;
        reports->last_seq = seq;
        reports->last_radar_ms = at;
        app_sit_remote_report((int)baud, at, (int)cm);
    }
}

void app_ext_task(void *arg)
{
    bool remote = false;
    ext_reports_t reports = {0};
    int fd = -1;
    for (;;) {
        bool selected = campus_net_uses_hotspot();
        if (remote != selected) {
            remote = selected;
            reports = (ext_reports_t){0};
            app_sit_source_reset(remote);
            app_sensor_source_reset(remote);
            atomic_store(&replies, 0);
            atomic_store(&timeouts, 0);
            atomic_store(&max_rtt_ms, 0);
        }
        if (!remote || !campus_net_online() || !atomic_load(&gateway)) {
            if (fd >= 0) close(fd);
            fd = -1;
        } else if (fd < 0) {
            fd = open_gateway();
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
        if (remote) app_sensor_remote_poll(esp_timer_get_time() / 1000);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

bool app_ext_command(const char *line)
{
    if (!strcmp(line, "EXT STATUS")) {
        printf(CAMPUS_USB_PREFIX "ext role=dashboard selected=%d connected=%d replies=%u timeouts=%u "
               "max_rtt_ms=%u\n", campus_net_uses_hotspot(), atomic_load(&gateway) != 0,
               atomic_load(&replies), atomic_load(&timeouts), atomic_load(&max_rtt_ms));
        app_sensor_print_status(CAMPUS_USB_PREFIX);
        app_sit_print_status(CAMPUS_USB_PREFIX);
    } else if (!strcmp(line, "EXT TONE")) {
        int fd = open_gateway();
        kiki_ext_reply_t reply;
        esp_err_t err = ESP_ERR_INVALID_STATE;
        if (fd >= 0) {
            err = exchange(fd, KIKI_EXT_TONE, 1500, &reply) ? (esp_err_t)ntohl(reply.result) : ESP_ERR_TIMEOUT;
            close(fd);
        }
        printf(CAMPUS_USB_PREFIX "ext_tone ok=%d err=%s\n", err == ESP_OK, esp_err_to_name(err));
    } else {
        return false;
    }
    return true;
}
