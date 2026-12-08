/* Extension firmware: version checks from KEXI, and updates the hub publishes for
 * the extension. The fetch task downloads the whole image into PSRAM, checks its
 * descriptor and SHA-256, then streams it to the extension over the hotspot
 * (KEXO). The extension reboots and keeps or rolls back the image by itself;
 * KEXI tells this board which happened. Only the Wi-Fi page shows progress. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_ext_ota.h"
#include "campus_net.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "kiki_ext_wifi_auth.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"
#include "psa/crypto.h"

#define CHECK_URL DASH_HUB_BASE "/api/device/ext-ota/check"
#define REPORT_URL DASH_HUB_BASE "/api/device/ext-ota/report"
#define IMAGE_URL DASH_HUB_BASE "/api/device/ext-ota/images/%s.bin"
#define SLOT_SIZE 0x600000
#define JOB_MAGIC UINT32_C(0x4a4f5845) /* "EXOJ" */
#define WAIT_MS (5 * 60 * 1000)        /* extension reboot + its own 180 s check */
#define SHOW_RESULT_MS (10 * 60 * 1000)
#define INFO_FRESH_MS 30000

extern const char hub_pem_start[] asm("_binary_hub_pem_start");

/* NVS dash/ext_job: the last relayed job, so a reboot never repeats or loses it. */
typedef struct {
    uint32_t magic;
    char job[33], target[65], error[32];
    uint8_t phase; /* dash_ext_ota_phase_t */
    bool acknowledged;
} job_t;

static SemaphoreHandle_t lock;
static job_t job;
static struct {
    kiki_ext_info_t info;
    bool have, valid, sensor_ok, validating_reported; /* have = answered at least once */
    unsigned misses;
    uint8_t pct;
    int64_t info_ms, wait_until_ms, result_until_ms, next_check_ms;
} live;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool active(uint8_t phase)
{
    return phase == DASH_EXT_OTA_DOWNLOADING || phase == DASH_EXT_OTA_SENDING ||
           phase == DASH_EXT_OTA_REBOOTING;
}

static void save_job(void)
{
    app_nvs_set_blob("dash", "ext_job", &job, sizeof(job));
}

/* Callers hold lock. */
static void set_phase(uint8_t phase, const char *error)
{
    job.phase = phase;
    if (error) snprintf(job.error, sizeof(job.error), "%s", error);
    if (!active(phase)) {
        job.acknowledged = false;
        live.result_until_ms = now_ms() + SHOW_RESULT_MS;
        live.next_check_ms = 0;
    }
    save_job();
    printf("dash: ext_ota phase=%u error=%s\n", (unsigned)phase, job.error);
}

void app_ext_ota_init(void)
{
    lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(lock ? ESP_OK : ESP_ERR_NO_MEM);
}

/* The saved job, once the config partition is up. Callers hold lock. */
static void load_job(void)
{
    static bool loaded;
    if (loaded || !campus_net_storage_ready()) return;
    loaded = true;
    size_t n = sizeof(job);
    if (app_nvs_get_blob("dash", "ext_job", &job, &n) != ESP_OK || n != sizeof(job) || job.magic != JOB_MAGIC) {
        memset(&job, 0, sizeof(job));
        return;
    }
    job.job[32] = job.target[64] = job.error[31] = 0;
    if (job.phase == DASH_EXT_OTA_DOWNLOADING || job.phase == DASH_EXT_OTA_SENDING) {
        set_phase(DASH_EXT_OTA_FAILED, "interrupted"); /* the extension never switched */
    } else if (job.phase == DASH_EXT_OTA_REBOOTING) {
        live.wait_until_ms = now_ms() + WAIT_MS;
    }
}

bool app_ext_ota_waiting(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    load_job();
    bool waiting = job.phase == DASH_EXT_OTA_REBOOTING;
    xSemaphoreGive(lock);
    return waiting;
}

bool app_ext_ota_active(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    load_job();
    bool running = active(job.phase);
    xSemaphoreGive(lock);
    return running;
}

void app_ext_ota_note_info(const kiki_ext_info_t *info, bool sensor_ok)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    load_job();
    live.sensor_ok = sensor_ok;
    if (!info) {
        if (++live.misses >= 3) live.valid = false;
        xSemaphoreGive(lock);
        return;
    }
    live.info = *info;
    live.have = live.valid = true;
    live.misses = 0;
    live.info_ms = now_ms();
    if (job.phase == DASH_EXT_OTA_REBOOTING) {
        char elf[65], last[65];
        app_hex(info->elf_sha256, 32, elf);
        app_hex(info->last_target, 32, last);
        const bool verified = ntohl(info->flags) & KIKI_EXT_INFO_VERIFIED;
        if (!strcmp(elf, job.target) && verified) {
            set_phase(DASH_EXT_OTA_SUCCEEDED, "");
        } else if (ntohl(info->last_ota) == KIKI_EXT_LAST_ROLLED_BACK && !strcmp(last, job.target)) {
            set_phase(DASH_EXT_OTA_ROLLED_BACK, "boot_rollback");
        }
    }
    xSemaphoreGive(lock);
}

void app_ext_ota_link_lost(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    live.valid = live.sensor_ok = false;
    live.misses = 0;
    xSemaphoreGive(lock);
}

void app_ext_ota_fill_status(dash_wifi_status_t *out)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    load_job();
    if (live.valid) {
        out->ext_fw = ntohl(live.info.wifi_magic) == KIKI_EXT_WIFI_MAGIC ? DASH_EXT_FW_MATCH : DASH_EXT_FW_MISMATCH;
        size_t len = strnlen(live.info.version, sizeof(live.info.version));
        if (len >= sizeof(out->ext_version)) len = sizeof(out->ext_version) - 1;
        memcpy(out->ext_version, live.info.version, len);
        out->ext_version[len] = 0;
    } else {
        out->ext_fw = live.misses >= 3 && live.sensor_ok ? DASH_EXT_FW_TOO_OLD : DASH_EXT_FW_UNKNOWN;
    }
    if (job.magic == JOB_MAGIC && (active(job.phase) || now_ms() < live.result_until_ms)) {
        out->ext_ota = job.phase;
        out->ext_ota_pct = live.pct;
    }
    xSemaphoreGive(lock);
}

void app_ext_ota_print_status(const char *prefix)
{
    dash_wifi_status_t s = {0};
    app_ext_ota_fill_status(&s);
    xSemaphoreTake(lock, portMAX_DELAY);
    char elf[65] = "";
    if (live.valid) app_hex(live.info.elf_sha256, 32, elf);
    printf("%sext_fw state=%u version=%s elf=%.12s verified=%d ota=%u pct=%u job=%.8s error=%s\n", prefix,
           (unsigned)s.ext_fw, s.ext_version[0] ? s.ext_version : "-", elf[0] ? elf : "-",
           live.valid && (ntohl(live.info.flags) & KIKI_EXT_INFO_VERIFIED), (unsigned)job.phase,
           (unsigned)live.pct, job.job[0] ? job.job : "-", job.error[0] ? job.error : "-");
    xSemaphoreGive(lock);
}

/* Hub device JSON for the extension, from its last KEXI answer. Reports may use a
 * stale answer (a failed update must still reach the hub). Callers hold lock. */
static bool device_json(char *out, size_t cap, bool allow_stale)
{
    if (!live.have || (!allow_stale && (!live.valid || now_ms() - live.info_ms > INFO_FRESH_MS))) return false;
    char mac[13], elf[65], slot[sizeof(live.info.slot)];
    app_hex(live.info.mac, 6, mac);
    app_hex(live.info.elf_sha256, 32, elf);
    memcpy(slot, live.info.slot, sizeof(slot));
    slot[sizeof(slot) - 1] = 0;
    if (strcmp(slot, "ota_0") && strcmp(slot, "ota_1")) return false;
    snprintf(out, cap, "\"device\":\"%s\",\"layout\":\"dual6-v1\",\"elf_sha256\":\"%s\",\"slot\":\"%s\","
             "\"verified\":%s", mac, elf, slot,
             (ntohl(live.info.flags) & KIKI_EXT_INFO_VERIFIED) ? "true" : "false");
    return true;
}

static int report(const char *token, const char *stage, const char *error, char *scratch, int cap)
{
    char dev[200], req[360];
    xSemaphoreTake(lock, portMAX_DELAY);
    bool known = device_json(dev, sizeof(dev), true);
    snprintf(req, sizeof(req), "{%s,\"job_id\":\"%s\",\"stage\":\"%s\",\"error\":\"%.31s\"}",
             dev, job.job, stage, error ? error : "");
    xSemaphoreGive(lock);
    int len;
    return known ? app_hub_json(REPORT_URL, token, req, scratch, cap, &len) : -1;
}

static void set_pct(uint32_t done, uint32_t total)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    live.pct = (uint8_t)(total ? (uint64_t)done * 100 / total : 0);
    xSemaphoreGive(lock);
}

/* Whole image into PSRAM; NULL on success, else a short reason for the hub. */
static const char *download(const char *token, const char *digest, const char *elf, uint32_t size, uint8_t *out)
{
    char url[160], auth[96];
    snprintf(url, sizeof(url), IMAGE_URL, digest);
    esp_http_client_config_t cfg = {.url = url, .cert_pem = hub_pem_start, .common_name = DASH_HUB_CN,
                                    .timeout_ms = 15000, .buffer_size = 2048, .disable_auto_redirect = true};
    app_hub_close(); /* the image download gets the internal heap the kept connection held */
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return "memory";
    snprintf(auth, sizeof(auth), "Bearer %s", token);
    esp_http_client_set_header(client, "Authorization", auth);
    mbedtls_platform_zeroize(auth, sizeof(auth));
    const char *error = NULL;
    if (esp_http_client_open(client, 0) != ESP_OK) {
        error = "transport";
    } else if (esp_http_client_fetch_headers(client) != size || esp_http_client_get_status_code(client) != 200 ||
               esp_http_client_is_chunked_response(client)) {
        error = "http_length";
    }
    const int64_t started = now_ms();
    for (uint32_t received = 0; !error && received < size;) {
        int n = esp_http_client_read(client, (char *)out + received, (int)(size - received > 4096 ? 4096 : size - received));
        if (n <= 0) error = "truncated";
        else if (now_ms() - started > 300000) error = "download_timeout";
        else received += (uint32_t)n, set_pct(received, size);
    }
    if (!error && !esp_http_client_is_complete_data_received(client)) error = "truncated";
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (error) return error;
    if (!app_image_head_ok(out, "kiki_extension", "ext1-", elf)) return "incompatible_image";
    uint8_t sum[32];
    size_t sum_len = 0;
    char sum_hex[65];
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_compute(PSA_ALG_SHA_256, out, size, sum, sizeof(sum), &sum_len) != PSA_SUCCESS ||
        sum_len != sizeof(sum)) {
        return "hash";
    }
    app_hex(sum, 32, sum_hex);
    return strcmp(sum_hex, digest) ? "sha256" : NULL;
}

static bool send_all(int fd, const void *data, size_t size)
{
    const uint8_t *p = data;
    while (size) {
        int n = send(fd, p, size, 0);
        if (n <= 0) return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

static bool recv_all(int fd, void *data, size_t size)
{
    uint8_t *p = data;
    while (size) {
        int n = recv(fd, p, size, 0);
        if (n <= 0) return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

/* An extension reply, authenticated against our challenge; UINT32_MAX if invalid. */
static uint32_t read_reply(int fd, const char *password, const uint8_t challenge[KIKI_EXT_OTA_CHALLENGE])
{
    kiki_ext_ota_reply_auth_t in;
    memcpy(in.challenge, challenge, KIKI_EXT_OTA_CHALLENGE);
    if (!recv_all(fd, &in.reply, sizeof(in.reply)) || ntohl(in.reply.magic) != KIKI_EXT_OTA_MAGIC ||
        !kiki_ext_wifi_auth(password, &in, offsetof(kiki_ext_ota_reply_auth_t, reply.auth), in.reply.auth, true)) {
        return UINT32_MAX;
    }
    return ntohl(in.reply.status);
}

static const char *status_text(uint32_t status)
{
    switch (status) {
    case KIKI_EXT_OTA_OK: return NULL;
    case KIKI_EXT_OTA_BAD_AUTH: return "ext_bad_auth";
    case KIKI_EXT_OTA_BAD_IMAGE: return "ext_bad_image";
    case KIKI_EXT_OTA_SAME: return "ext_same";
    case KIKI_EXT_OTA_BUSY: return "ext_busy";
    case KIKI_EXT_OTA_FLASH: return "ext_flash";
    case KIKI_EXT_OTA_HASH: return "ext_hash";
    case KIKI_EXT_OTA_TIMEOUT: return "ext_timeout";
    default: return "ext_no_reply";
    }
}

/* Stream the verified image to the extension (KEXO). NULL once it accepted it. */
static const char *relay(const uint8_t *image, uint32_t size, const char *digest, const char *elf)
{
    if (!campus_net_uses_hotspot() || !campus_net_online()) return "not_on_hotspot";
    char password[64];
    if (!campus_net_copy_hotspot_password(password)) return "no_password";
    kiki_ext_ota_header_auth_t out = {.header = {
        .magic = htonl(KIKI_EXT_OTA_MAGIC), .version = htonl(KIKI_EXT_OTA_VERSION), .size = htonl(size)}};
    for (int i = 0; i < 32; ++i) {
        unsigned a, b;
        sscanf(digest + i * 2, "%2x", &a);
        sscanf(elf + i * 2, "%2x", &b);
        out.header.sha256[i] = (uint8_t)a;
        out.header.elf_sha256[i] = (uint8_t)b;
    }
    const char *error = NULL;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(KIKI_EXT_OTA_PORT),
                                   .sin_addr.s_addr = inet_addr(KIKI_EXT_IP)};
    const struct timeval wait = {.tv_sec = 15};
    if (fd < 0) {
        error = "socket";
    } else if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) != 0 ||
               setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait)) != 0 ||
               connect(fd, (const struct sockaddr *)&to, sizeof(to)) != 0) {
        error = "ext_connect"; /* an extension without the receiver refuses here */
    } else if (!recv_all(fd, out.challenge, sizeof(out.challenge)) ||
               !kiki_ext_wifi_auth(password, &out, offsetof(kiki_ext_ota_header_auth_t, header.auth),
                                   out.header.auth, false) ||
               !send_all(fd, &out.header, sizeof(out.header))) {
        error = "ext_handshake";
    } else {
        error = status_text(read_reply(fd, password, out.challenge));
    }
    for (uint32_t sent = 0; !error && sent < size;) {
        uint32_t n = size - sent > 4096 ? 4096 : size - sent;
        if (!send_all(fd, image + sent, n)) error = "ext_send";
        else sent += n, set_pct(sent, size);
    }
    if (!error) error = status_text(read_reply(fd, password, out.challenge));
    mbedtls_platform_zeroize(password, sizeof(password));
    if (fd >= 0) close(fd);
    return error;
}

void app_ext_ota_poll(const char *token, char *scratch, int capacity)
{
    const int64_t now = now_ms();
    xSemaphoreTake(lock, portMAX_DELAY);
    load_job();
    if (job.phase == DASH_EXT_OTA_REBOOTING && live.wait_until_ms && now > live.wait_until_ms) {
        set_phase(DASH_EXT_OTA_FAILED, "verify_timeout");
    }
    const bool due = now >= live.next_check_ms;
    if (due) live.next_check_ms = now + (job.phase == DASH_EXT_OTA_REBOOTING ? 5000 : 30000);
    const bool unreported = job.magic == JOB_MAGIC && !active(job.phase) && !job.acknowledged;
    const uint8_t phase = job.phase;
    const bool report_validating = phase == DASH_EXT_OTA_REBOOTING && live.valid && !live.validating_reported &&
                                   !(ntohl(live.info.flags) & KIKI_EXT_INFO_VERIFIED);
    char error[32];
    memcpy(error, job.error, sizeof(error));
    xSemaphoreGive(lock);
    if (!due || !campus_net_uses_hotspot()) return;

    if (unreported) {
        const char *stage = phase == DASH_EXT_OTA_SUCCEEDED ? "succeeded" :
                            phase == DASH_EXT_OTA_ROLLED_BACK ? "rolled_back" : "failed";
        int status = report(token, stage, error, scratch, capacity);
        if (status == 200 || status == 409 || status == 404 || status == 400) {
            xSemaphoreTake(lock, portMAX_DELAY);
            job.acknowledged = true;
            save_job();
            xSemaphoreGive(lock);
        }
    }
    if (report_validating && report(token, "validating", "", scratch, capacity) == 200) {
        xSemaphoreTake(lock, portMAX_DELAY);
        live.validating_reported = true;
        xSemaphoreGive(lock);
    }
    if (phase == DASH_EXT_OTA_REBOOTING) return;

    char dev[200], req[220];
    xSemaphoreTake(lock, portMAX_DELAY);
    bool known = device_json(dev, sizeof(dev), false);
    char running[65] = "";
    if (known) app_hex(live.info.elf_sha256, 32, running);
    xSemaphoreGive(lock);
    if (!known) return;
    snprintf(req, sizeof(req), "{%s}", dev);
    int len = 0;
    if (app_hub_json(CHECK_URL, token, req, scratch, capacity, &len) != 200) return;
    cJSON *root = cJSON_ParseWithLength(scratch, (size_t)len);
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "update");
    const char *id = app_json_str(m, "job_id"), *digest = app_json_str(m, "sha256"), *elf = app_json_str(m, "elf_sha256");
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(m, "size");
    const bool valid = cJSON_IsObject(m) && app_hex_string(id, 32) && app_hex_string(digest, 64) &&
        app_hex_string(elf, 64) && !strcmp(app_json_str(m, "layout"), "dual6-v1") &&
        !strcmp(app_json_str(m, "chip"), "esp32s3") && !strcmp(app_json_str(m, "project"), "kiki_extension") &&
        !strncmp(app_json_str(m, "version"), "ext1-", 5) && cJSON_IsNumber(size) &&
        size->valuedouble == size->valueint && size->valueint >= 0x100 && size->valueint <= SLOT_SIZE;
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool fresh = valid && strcmp(id, job.job) && strcmp(elf, running);
    xSemaphoreGive(lock);
    dash_state_t *st = app_lock();
    const bool idle = st->ota.phase == DASH_OTA_IDLE || st->ota.phase >= DASH_OTA_SUCCEEDED;
    app_unlock(false);
    if (!fresh || !idle || campus_net_route_pending()) {
        cJSON_Delete(root);
        return;
    }
    const uint32_t bytes = (uint32_t)size->valueint;
    char digest_copy[65], elf_copy[65];
    memcpy(digest_copy, digest, 65);
    memcpy(elf_copy, elf, 65);
    xSemaphoreTake(lock, portMAX_DELAY);
    memset(&job, 0, sizeof(job));
    job.magic = JOB_MAGIC;
    memcpy(job.job, id, 33);
    memcpy(job.target, elf, 65);
    live.pct = 0;
    live.validating_reported = false;
    set_phase(DASH_EXT_OTA_DOWNLOADING, "");
    xSemaphoreGive(lock);
    cJSON_Delete(root);
    app_player_request(DASH_PLAYER_STOP, -1);
    if (!app_player_wait_stream_end(2000)) printf("dash: ota: a record is still streaming\n");

    const char *failure = report(token, "downloading", "", scratch, capacity) == 200 ? NULL : "task_unavailable";
    uint8_t *image = failure ? NULL : heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!failure && !image) failure = "memory";
    if (!failure) failure = download(token, digest_copy, elf_copy, bytes, image);
    if (!failure) {
        xSemaphoreTake(lock, portMAX_DELAY);
        live.pct = 0;
        set_phase(DASH_EXT_OTA_SENDING, "");
        xSemaphoreGive(lock);
        report(token, "verifying", "", scratch, capacity);
        failure = relay(image, bytes, digest_copy, elf_copy);
    }
    heap_caps_free(image);
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!failure) {
        live.wait_until_ms = now_ms() + WAIT_MS;
        live.next_check_ms = now_ms() + 5000;
        set_phase(DASH_EXT_OTA_REBOOTING, "");
    } else if (!strcmp(failure, "ext_same")) {
        set_phase(DASH_EXT_OTA_SUCCEEDED, "");
    } else {
        set_phase(DASH_EXT_OTA_FAILED, failure);
    }
    xSemaphoreGive(lock);
    if (!failure) report(token, "rebooting", "", scratch, capacity);
}
