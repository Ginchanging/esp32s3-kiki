/* Extension updates relayed by the main board over the hotspot (KEXO), and the
 * boot check that keeps or rolls back a relayed image. USB flashes are kept at
 * once, as before. The record in NVS dash/ext_ota lets KEXI report the result. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "campus_net.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "ext_ota.h"
#include "ext_music.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "kiki_ext_wifi_auth.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "psa/crypto.h"

#define PREFIX CAMPUS_USB_PREFIX
#define RECORD_MAGIC UINT32_C(0x4f545845) /* "EXTO" */
#define SETTLE_MS 10000                   /* run at least this long before keeping an image */
#ifdef EXT_OTA_TEST_FAIL_BOOT
#define CHECK_MS 30000 /* explicitly marked rollback-test build */
#else
#define CHECK_MS 180000
#endif

typedef struct {
    uint32_t magic, result; /* KIKI_EXT_LAST_* */
    uint8_t target[32];     /* ELF SHA-256 of the relayed image */
} record_t;

static portMUX_TYPE record_lock = portMUX_INITIALIZER_UNLOCKED;
static record_t record;
static esp_netif_t *ap_netif;
static const char *password;
static ext_ota_healthy_fn healthy_fn;
static uint8_t chunk[4096];

/* Clients must notice the restart: an access point that is back within the
 * beacon timeout would otherwise silently drop the frames of stations that
 * still believe they are associated (seen with the main board). */
static void drop_clients(void)
{
    esp_wifi_deauth_sta(0);
    vTaskDelay(pdMS_TO_TICKS(300));
}

static const uint8_t *running_elf(void)
{
    return esp_app_get_description()->app_elf_sha256;
}

static bool pending_verify(void)
{
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

static esp_err_t save_record(uint32_t result, const uint8_t target[32])
{
    record_t copy;
    portENTER_CRITICAL(&record_lock);
    record.magic = RECORD_MAGIC;
    record.result = result;
    if (target) memcpy(record.target, target, sizeof(record.target));
    copy = record;
    portEXIT_CRITICAL(&record_lock);
    nvs_handle_t settings;
    esp_err_t err = nvs_open_from_partition(CAMPUS_NVS_PARTITION, "dash", NVS_READWRITE, &settings);
    if (err == ESP_OK) {
        err = nvs_set_blob(settings, "ext_ota", &copy, sizeof(copy));
        if (err == ESP_OK) err = nvs_commit(settings);
        nvs_close(settings);
    }
    return err;
}

static void verifier(void *arg)
{
    const int64_t start = esp_timer_get_time() / 1000;
    for (;;) {
        const int64_t elapsed = esp_timer_get_time() / 1000 - start;
        bool healthy = elapsed >= SETTLE_MS && healthy_fn && healthy_fn();
#ifdef EXT_OTA_TEST_FAIL_BOOT
        healthy = false;
#endif
        if (healthy && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            save_record(KIKI_EXT_LAST_OK, NULL);
            printf(PREFIX "ext_ota boot=confirmed\n");
            vTaskDelete(NULL);
        }
        if (elapsed >= CHECK_MS) {
            /* The record stays PENDING; the old image sees that and reports ROLLED_BACK. */
            printf(PREFIX "ext_ota boot=rollback\n");
            drop_clients();
            esp_ota_mark_app_invalid_rollback_and_reboot();
            esp_restart();
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void ext_ota_boot(ext_ota_healthy_fn healthy)
{
    healthy_fn = healthy;
    nvs_handle_t settings;
    size_t length = sizeof(record);
    if (nvs_open_from_partition(CAMPUS_NVS_PARTITION, "dash", NVS_READONLY, &settings) == ESP_OK) {
        if (nvs_get_blob(settings, "ext_ota", &record, &length) != ESP_OK || length != sizeof(record) ||
            record.magic != RECORD_MAGIC) {
            memset(&record, 0, sizeof(record));
        }
        nvs_close(settings);
    }
    const bool pending = pending_verify();
    const bool target_running = record.magic == RECORD_MAGIC &&
                                !memcmp(record.target, running_elf(), sizeof(record.target));
    if (record.magic == RECORD_MAGIC && record.result == KIKI_EXT_LAST_PENDING) {
        if (target_running && pending) {
            if (xTaskCreate(verifier, "ext_verify", 3072, NULL, 2, NULL) == pdPASS) return;
            esp_ota_mark_app_invalid_rollback_and_reboot();
            esp_restart();
        }
        save_record(target_running ? KIKI_EXT_LAST_OK : KIKI_EXT_LAST_ROLLED_BACK, NULL);
    }
    /* USB flashes use pending verification too; provisioning can be offline. */
    if (pending) ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
}

void ext_ota_fill_info(kiki_ext_info_t *info, uint32_t boot_id)
{
    const esp_app_desc_t *desc = esp_app_get_description();
    info->info_version = htonl(KIKI_EXT_INFO_VERSION);
    info->wifi_magic = htonl(KIKI_EXT_WIFI_MAGIC);
    info->ota_version = htonl(KIKI_EXT_OTA_VERSION);
    info->boot_id = htonl(boot_id);
    info->flags = htonl(pending_verify() ? 0 : KIKI_EXT_INFO_VERIFIED);
    portENTER_CRITICAL(&record_lock);
    info->last_ota = htonl(record.magic == RECORD_MAGIC ? record.result : KIKI_EXT_LAST_NONE);
    memcpy(info->last_target, record.target, sizeof(info->last_target));
    portEXIT_CRITICAL(&record_lock);
    esp_read_mac(info->mac, ESP_MAC_WIFI_STA);
    memcpy(info->elf_sha256, desc->app_elf_sha256, sizeof(info->elf_sha256));
    strlcpy(info->version, desc->version, sizeof(info->version));
    const esp_partition_t *running = esp_ota_get_running_partition();
    strlcpy(info->slot, running ? running->label : "", sizeof(info->slot));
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

static void reply(int fd, const uint8_t challenge[KIKI_EXT_OTA_CHALLENGE], uint32_t status)
{
    kiki_ext_ota_reply_auth_t signed_reply = {.reply = {.magic = htonl(KIKI_EXT_OTA_MAGIC), .status = htonl(status)}};
    memcpy(signed_reply.challenge, challenge, KIKI_EXT_OTA_CHALLENGE);
    if (kiki_ext_wifi_auth(password, &signed_reply, offsetof(kiki_ext_ota_reply_auth_t, reply.auth),
                           signed_reply.reply.auth, false)) {
        send_all(fd, &signed_reply.reply, sizeof(signed_reply.reply));
    }
}

/* One transfer. Returns true when the new image is selected for the next boot. */
static bool receive(int fd)
{
    uint8_t challenge[KIKI_EXT_OTA_CHALLENGE];
    esp_fill_random(challenge, sizeof(challenge));
    kiki_ext_ota_header_auth_t in;
    memcpy(in.challenge, challenge, sizeof(challenge));
    if (!send_all(fd, challenge, sizeof(challenge)) || !recv_all(fd, &in.header, sizeof(in.header))) return false;
    const kiki_ext_ota_header_t *head = &in.header;
    const uint32_t size = ntohl(head->size);
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    uint32_t status = KIKI_EXT_OTA_OK;
    if (ntohl(head->magic) != KIKI_EXT_OTA_MAGIC || ntohl(head->version) != KIKI_EXT_OTA_VERSION ||
        !kiki_ext_wifi_auth(password, &in, offsetof(kiki_ext_ota_header_auth_t, header.auth),
                            in.header.auth, true)) {
        status = KIKI_EXT_OTA_BAD_AUTH;
    } else if (pending_verify()) {
        status = KIKI_EXT_OTA_BUSY;
    } else if (!next || size < 0x100 || size > next->size) {
        status = KIKI_EXT_OTA_BAD_IMAGE;
    } else if (!memcmp(head->elf_sha256, running_elf(), 32)) {
        status = KIKI_EXT_OTA_SAME;
    }
    if (status == KIKI_EXT_OTA_OK) ext_music_ota(true);
    reply(fd, challenge, status);
    if (status != KIKI_EXT_OTA_OK) return false;

    printf(PREFIX "ext_ota receiving bytes=%lu\n", (unsigned long)size);
    esp_ota_handle_t handle = 0;
    psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
    bool begun = false;
    if (esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) {
        status = KIKI_EXT_OTA_FLASH;
    } else {
        begun = true;
        if (psa_crypto_init() != PSA_SUCCESS || psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS) {
            status = KIKI_EXT_OTA_HASH;
        }
    }
    for (uint32_t received = 0; status == KIKI_EXT_OTA_OK && received < size;) {
        size_t want = size - received < sizeof(chunk) ? size - received : sizeof(chunk);
        int n = recv(fd, chunk, want, 0);
        if (n <= 0) status = KIKI_EXT_OTA_TIMEOUT;
        else if (psa_hash_update(&hash, chunk, (size_t)n) != PSA_SUCCESS) status = KIKI_EXT_OTA_HASH;
        else if (esp_ota_write(handle, chunk, (size_t)n) != ESP_OK) status = KIKI_EXT_OTA_FLASH;
        else received += (uint32_t)n;
    }
    uint8_t sum[32];
    size_t sum_size = 0;
    if (status == KIKI_EXT_OTA_OK &&
        (psa_hash_finish(&hash, sum, sizeof(sum), &sum_size) != PSA_SUCCESS || sum_size != sizeof(sum) ||
         memcmp(sum, head->sha256, sizeof(sum)))) {
        status = KIKI_EXT_OTA_HASH;
    }
    psa_hash_abort(&hash);
    if (status == KIKI_EXT_OTA_OK) {
        begun = false;
        if (esp_ota_end(handle) != ESP_OK) status = KIKI_EXT_OTA_BAD_IMAGE;
    }
    esp_app_desc_t desc;
    if (status == KIKI_EXT_OTA_OK &&
        (esp_ota_get_partition_description(next, &desc) != ESP_OK ||
         strncmp(desc.project_name, "kiki_extension", sizeof(desc.project_name)) ||
         strncmp(desc.version, "ext1-", 5) || memcmp(desc.app_elf_sha256, head->elf_sha256, 32))) {
        status = KIKI_EXT_OTA_BAD_IMAGE;
    }
    if (status == KIKI_EXT_OTA_OK && save_record(KIKI_EXT_LAST_PENDING, head->elf_sha256) != ESP_OK) {
        status = KIKI_EXT_OTA_FLASH;
    }
    if (status == KIKI_EXT_OTA_OK && esp_ota_set_boot_partition(next) != ESP_OK) {
        save_record(KIKI_EXT_LAST_NONE, NULL);
        status = KIKI_EXT_OTA_FLASH;
    }
    if (begun) esp_ota_abort(handle);
    if (status != KIKI_EXT_OTA_OK) ext_music_ota(false);
    reply(fd, challenge, status);
    printf(PREFIX "ext_ota received status=%lu\n", (unsigned long)status);
    return status == KIKI_EXT_OTA_OK;
}

static void receiver(void *arg)
{
    const struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(KIKI_EXT_OTA_PORT),
                                        .sin_addr.s_addr = inet_addr(KIKI_EXT_IP)};
    for (;;) {
        if (!esp_netif_is_netif_up(ap_netif)) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        int server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct ifreq iface = {0};
        const int reuse = 1;
        if (server >= 0 && esp_netif_get_netif_impl_name(ap_netif, iface.ifr_name) == ESP_OK &&
            setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0 &&
            setsockopt(server, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface)) == 0 &&
            bind(server, (const struct sockaddr *)&address, sizeof(address)) == 0 && listen(server, 1) == 0) {
            for (;;) {
                int fd = accept(server, NULL, NULL);
                if (fd < 0) break;
                const struct timeval wait = {.tv_sec = 15};
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait));
                const bool restart = receive(fd);
                shutdown(fd, SHUT_RDWR);
                close(fd);
                if (restart) {
                    vTaskDelay(pdMS_TO_TICKS(1500)); /* let the main board report the hand-over */
                    drop_clients();
                    esp_restart();
                }
            }
        }
        if (server >= 0) close(server);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void ext_ota_start(esp_netif_t *ap, const char *pass)
{
    ap_netif = ap;
    password = pass;
    ESP_ERROR_CHECK(xTaskCreate(receiver, "ext_ota", 6144, NULL, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
