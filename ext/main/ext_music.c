/* Kiki's records on the extension (KEXM, kiki_ext_protocol.h). The receiver task takes one
 * song at a time from the main board into PSRAM; the player task starts once a second is
 * buffered. Only the receiver frees or replaces the song, and it bumps `generation` under the lock,
 * so the player (which copies each block under the same lock) lets go at once. Pausing closes
 * I2S and releases the speaker, so sounds play while a record waits. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "campus_net.h"
#include "dash_adpcm.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "ext_audio.h"
#include "ext_music.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "kiki_ext_wifi_auth.h"
#include "lwip/sockets.h"
#include "psa/crypto.h"

#define PREFIX CAMPUS_USB_PREFIX
/* Records are normalized to -1 dBFS; the synthesized sounds peak near -21 dBFS. This keeps a
 * song at volume 50 % about as loud as the sounds, and clipping at 100 % rare. */
#define MUSIC_GAIN 0.35f
#define START_MS 1000   /* audio buffered before playing starts */
#define HEADER_MAX 4096 /* the WAV header must arrive within this many bytes */
#define RECV_CHUNK 4096
#define HASH_CHUNK 256 /* ESP-IDF SHA block-mode limit on S3: avoid DMA reads from the PSRAM buffer */
#define CONTROL_LEASE_MS 5000

enum { MODE_STOPPED, MODE_PLAY, MODE_PAUSE };

/* The receiver owns the allocation. The lock protects the playback state and
 * publishes completed portions of the buffer to the player. */
static SemaphoreHandle_t lock;
static uint8_t *song;
static uint32_t song_size;
static uint8_t song_sha[32];
static dash_adpcm_info_t info;
static uint32_t loaded, pos;
static unsigned generation;
static int mode = MODE_STOPPED, state = KIKI_EXT_MUSIC_IDLE;
static bool complete, updating;
static TickType_t last_control;
static atomic_uint loads, underruns;
static TaskHandle_t player;
static esp_netif_t *ap_netif;
static const char *password;

typedef struct {
    int16_t pcm[DASH_ADPCM_MAX_SAMPLES];
    uint8_t block[DASH_ADPCM_MAX_BLOCK];
} decode_buffers_t;

static void wake(void)
{
    if (player) xTaskNotifyGive(player);
}

/* ------------------------------------------------------------ player */

static void pause_locked(void)
{
    if (mode == MODE_PLAY) {
        mode = MODE_PAUSE;
        state = KIKI_EXT_MUSIC_PAUSED;
    }
}

static bool playing_locked(void)
{
    if (xTaskGetTickCount() - last_control >= pdMS_TO_TICKS(CONTROL_LEASE_MS)) pause_locked();
    return mode == MODE_PLAY;
}

/* Called with the lock before claiming I2S, and again afterwards since an
 * audio effect can hold it while the track or playback command changes. */
static bool ready_locked(void)
{
    if (!playing_locked() || !info.rate) return false;
    if (pos >= info.samples) {
        if (complete) {
            mode = MODE_STOPPED;
            state = KIKI_EXT_MUSIC_ENDED;
            printf(PREFIX "ext_music ended\n");
        }
        return false;
    }
    const uint32_t start_samples = info.rate * START_MS / 1000;
    const uint32_t blocks = (start_samples + info.block_samples - 1) / info.block_samples;
    const uint32_t bytes = blocks * info.block_align;
    const uint32_t need = info.data_offset + (bytes < info.data_bytes ? bytes : info.data_bytes);
    return loaded >= need;
}

static esp_err_t play(i2s_chan_handle_t tx, const dash_adpcm_info_t *in, unsigned gen,
                      uint32_t at, decode_buffers_t *buf)
{
    int16_t frames[EXT_AUDIO_CHUNK][2];
    uint32_t next_block = at / in->block_samples, skip = at % in->block_samples;
    size_t have = 0, used = 0;
    bool first = true, starved = false;
    for (;;) {
        bool waiting = false, gone = false;
        int n = 0;
        while (n < EXT_AUDIO_CHUNK && at < in->samples) {
            if (used >= have) {
                const uint32_t offset = next_block * in->block_align;
                const uint32_t left = in->data_bytes - offset;
                const uint32_t len = left < in->block_align ? left : in->block_align;
                const uint32_t off = in->data_offset + offset;
                xSemaphoreTake(lock, portMAX_DELAY);
                gone = gen != generation;
                waiting = loaded < off + len;
                if (!gone && !waiting) memcpy(buf->block, song + off, len);
                xSemaphoreGive(lock);
                if (gone || waiting) break;
                have = dash_adpcm_decode_block(buf->block, len, buf->pcm);
                used = skip;
                skip = 0;
                ++next_block;
            }
            float v = buf->pcm[used++] * MUSIC_GAIN;
            if (first) v = v * n / EXT_AUDIO_CHUNK;
            frames[n][0] = frames[n][1] = (int16_t)v;
            ++n;
            ++at;
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        const bool leave = generation != gen || !playing_locked();
        xSemaphoreGive(lock);
        for (int i = 0; leave && i < n; ++i) {
            frames[i][0] = frames[i][1] = (int16_t)(frames[i][0] * (n - 1 - i) / n);
        }
        for (int i = n; i < EXT_AUDIO_CHUNK; ++i) frames[i][0] = frames[i][1] = 0;
        if (leave && !n) return ESP_OK;
        esp_err_t err = ext_audio_write(tx, frames);
        xSemaphoreTake(lock, portMAX_DELAY);
        if (err == ESP_OK && generation == gen) {
            pos = at;
            if (mode == MODE_PLAY) state = waiting && !n ? KIKI_EXT_MUSIC_LOADING : KIKI_EXT_MUSIC_PLAYING;
        }
        xSemaphoreGive(lock);
        if (waiting && !starved) atomic_fetch_add(&underruns, 1);
        starved = waiting;
        first = first && n == 0;
        if (err != ESP_OK || leave || at >= in->samples) return err;
    }
}

static void player_task(void *arg)
{
    decode_buffers_t *buf = arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
        xSemaphoreTake(lock, portMAX_DELAY);
        bool ready = ready_locked();
        xSemaphoreGive(lock);
        if (!ready || !ext_audio_claim(2000)) continue;

        xSemaphoreTake(lock, portMAX_DELAY);
        ready = ready_locked();
        const dash_adpcm_info_t in = info;
        const unsigned gen = generation;
        const uint32_t at = pos;
        xSemaphoreGive(lock);

        if (ready) {
            i2s_chan_handle_t tx = NULL;
            esp_err_t err = ext_audio_open(in.rate, &tx);
            if (err == ESP_OK) {
                err = play(tx, &in, gen, at, buf);
                ext_audio_close(tx);
            }
            xSemaphoreTake(lock, portMAX_DELAY);
            if (generation == gen && err != ESP_OK) {
                mode = MODE_STOPPED;
                state = KIKI_EXT_MUSIC_ERROR;
                printf(PREFIX "ext_music audio_error=%s\n", esp_err_to_name(err));
            } else if (generation == gen && pos >= in.samples) {
                ready_locked(); /* report ended after the DAC tail and final hash */
            }
            xSemaphoreGive(lock);
        }
        ext_audio_release();
    }
}

/* ------------------------------------------------------------ receiver */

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

static void reply(int fd, const uint8_t challenge[KIKI_EXT_MUSIC_CHALLENGE], uint32_t status)
{
    kiki_ext_music_reply_auth_t signed_reply = {
        .reply = {.magic = htonl(KIKI_EXT_MUSIC_MAGIC), .status = htonl(status)}};
    memcpy(signed_reply.challenge, challenge, KIKI_EXT_MUSIC_CHALLENGE);
    if (kiki_ext_wifi_auth(password, &signed_reply, offsetof(kiki_ext_music_reply_auth_t, reply.auth),
                           signed_reply.reply.auth, false)) {
        send_all(fd, &signed_reply.reply, sizeof(signed_reply.reply));
    }
}

/* Under the lock. The player notices the new generation and lets go. */
static void drop_locked(void)
{
    ++generation;
    if (song) heap_caps_free(song);
    song = NULL;
    song_size = 0;
    memset(song_sha, 0, sizeof(song_sha));
    info = (dash_adpcm_info_t){0};
    complete = false;
    loaded = pos = 0;
}

static psa_status_t hash_audio(psa_hash_operation_t *hash, const uint8_t *data, size_t length)
{
    while (length) {
        const size_t chunk = length < HASH_CHUNK ? length : HASH_CHUNK;
        psa_status_t result = psa_hash_update(hash, data, chunk);
        if (result != PSA_SUCCESS) return result;
        data += chunk;
        length -= chunk;
    }
    return PSA_SUCCESS;
}

static void receive(int fd)
{
    uint8_t challenge[KIKI_EXT_MUSIC_CHALLENGE];
    esp_fill_random(challenge, sizeof(challenge));
    kiki_ext_music_header_auth_t in;
    memcpy(in.challenge, challenge, sizeof(challenge));
    if (!send_all(fd, challenge, sizeof(challenge)) || !recv_all(fd, &in.header, sizeof(in.header))) return;
    const uint32_t size = ntohl(in.header.size);
    uint32_t status = KIKI_EXT_MUSIC_OK;
    if (ntohl(in.header.magic) != KIKI_EXT_MUSIC_MAGIC || ntohl(in.header.version) != KIKI_EXT_MUSIC_VERSION ||
        !kiki_ext_wifi_auth(password, &in, offsetof(kiki_ext_music_header_auth_t, header.auth),
                            in.header.auth, true)) {
        status = KIKI_EXT_MUSIC_BAD_AUTH;
    } else if (size < 64 || size > KIKI_EXT_MUSIC_MAX) {
        status = KIKI_EXT_MUSIC_BAD_FILE;
    } else {
        xSemaphoreTake(lock, portMAX_DELAY);
        if (updating) {
            status = KIKI_EXT_MUSIC_UPDATING;
        } else if (song && complete && song_size == size && !memcmp(song_sha, in.header.sha256, 32)) {
            status = KIKI_EXT_MUSIC_SAME; /* already here: start it again from the top */
            ++generation;
            pos = 0;
        } else {
            drop_locked();
            song = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
            if (!song) {
                status = KIKI_EXT_MUSIC_NO_MEMORY;
                mode = MODE_STOPPED;
                state = KIKI_EXT_MUSIC_ERROR;
            } else {
                song_size = size;
                memcpy(song_sha, in.header.sha256, sizeof(song_sha));
            }
        }
        if (status == KIKI_EXT_MUSIC_OK || status == KIKI_EXT_MUSIC_SAME) {
            mode = MODE_PLAY;
            state = KIKI_EXT_MUSIC_LOADING;
            last_control = xTaskGetTickCount();
        }
        xSemaphoreGive(lock);
    }
    reply(fd, challenge, status);
    wake();
    if (status != KIKI_EXT_MUSIC_OK) {
        printf(PREFIX "ext_music load status=%lu\n", (unsigned long)status);
        return;
    }
    atomic_fetch_add(&loads, 1);

    /* Only this task frees or replaces the song, so it may write into it without the lock. */
    uint8_t *dst = song;
    psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
    psa_status_t hash_result = psa_crypto_init();
    if (hash_result == PSA_SUCCESS) hash_result = psa_hash_setup(&hash, PSA_ALG_SHA_256);
    if (hash_result != PSA_SUCCESS) status = KIKI_EXT_MUSIC_HASH_ENGINE;
    bool have_header = false;
    uint32_t received = 0;
    while (status == KIKI_EXT_MUSIC_OK && received < size) {
        const size_t want = size - received < RECV_CHUNK ? size - received : RECV_CHUNK;
        const int n = recv(fd, dst + received, want, 0);
        if (n <= 0) {
            status = KIKI_EXT_MUSIC_TIMEOUT;
            break;
        }
        hash_result = hash_audio(&hash, dst + received, (size_t)n);
        if (hash_result != PSA_SUCCESS) {
            status = KIKI_EXT_MUSIC_HASH_ENGINE;
            break;
        }
        received += (uint32_t)n;
        dash_adpcm_info_t parsed = {0};
        if (!have_header) {
            have_header = dash_adpcm_parse_wav(dst, received < HEADER_MAX ? received : HEADER_MAX, size, &parsed);
            if (!have_header && (received >= HEADER_MAX || received == size)) {
                status = KIKI_EXT_MUSIC_BAD_FILE;
            }
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        if (parsed.rate) info = parsed;
        loaded = received;
        xSemaphoreGive(lock);
        wake();
    }
    uint8_t sum[32];
    size_t sum_size = 0;
    if (status == KIKI_EXT_MUSIC_OK) {
        hash_result = psa_hash_finish(&hash, sum, sizeof(sum), &sum_size);
        if (hash_result != PSA_SUCCESS || sum_size != sizeof(sum)) status = KIKI_EXT_MUSIC_HASH_ENGINE;
        else if (memcmp(sum, in.header.sha256, sizeof(sum))) status = KIKI_EXT_MUSIC_HASH;
    }
    psa_hash_abort(&hash);
    xSemaphoreTake(lock, portMAX_DELAY);
    if (status == KIKI_EXT_MUSIC_OK) {
        complete = true;
    } else {
        drop_locked();
        mode = MODE_STOPPED;
        state = KIKI_EXT_MUSIC_ERROR;
    }
    xSemaphoreGive(lock);
    reply(fd, challenge, status);
    wake();
    printf(PREFIX "ext_music received status=%lu bytes=%lu/%lu psa=%ld\n", (unsigned long)status,
           (unsigned long)received, (unsigned long)size, (long)hash_result);
}

static void receiver_task(void *arg)
{
    (void)arg;
    const struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(KIKI_EXT_MUSIC_PORT),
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
                receive(fd);
                shutdown(fd, SHUT_RDWR);
                close(fd);
            }
        }
        if (server >= 0) close(server);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* ------------------------------------------------------------ control */

static void stop_locked(void)
{
    if (mode != MODE_STOPPED || state == KIKI_EXT_MUSIC_ENDED) {
        ++generation;
        pos = 0;
        mode = MODE_STOPPED;
        state = KIKI_EXT_MUSIC_IDLE;
    }
}

static void snapshot_locked(kiki_ext_music_t *out)
{
    out->state = htonl((uint32_t)state);
    out->loaded = htonl(loaded);
    out->size = htonl(song_size);
    memcpy(out->id, song_sha, sizeof(out->id));
    out->dur_ms = htonl(dash_adpcm_duration_ms(&info));
    out->pos_ms = htonl(info.rate ? (uint32_t)((uint64_t)pos * 1000 / info.rate) : 0);
}

void ext_music_command(uint32_t command, kiki_ext_music_t *out)
{
    if (!lock) {
        out->state = htonl(KIKI_EXT_MUSIC_ERROR);
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    last_control = xTaskGetTickCount();
    switch (command) {
    case KIKI_EXT_MUSIC_PAUSE:
        pause_locked();
        break;
    case KIKI_EXT_MUSIC_RESUME:
        if (mode == MODE_PAUSE && !updating) {
            mode = MODE_PLAY;
            state = KIKI_EXT_MUSIC_LOADING;
        }
        break;
    case KIKI_EXT_MUSIC_STOP:
        stop_locked();
        break;
    default:
        break;
    }
    snapshot_locked(out);
    xSemaphoreGive(lock);
    if (command != KIKI_EXT_MUSIC_STATUS) wake();
}

void ext_music_pause(void)
{
    if (!lock) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    pause_locked();
    xSemaphoreGive(lock);
    wake();
}

void ext_music_ota(bool active)
{
    if (!lock) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    updating = active;
    if (active) stop_locked();
    xSemaphoreGive(lock);
    wake();
}

void ext_music_print_status(const char *prefix)
{
    kiki_ext_music_t now = {0};
    int current_mode = MODE_STOPPED;
    if (lock) {
        xSemaphoreTake(lock, portMAX_DELAY);
        snapshot_locked(&now);
        current_mode = mode;
        xSemaphoreGive(lock);
    }
    printf("%sext_music state=%lu mode=%d loaded=%lu size=%lu pos_ms=%lu dur_ms=%lu loads=%u underruns=%u "
           "psram_free=%u\n", prefix, (unsigned long)ntohl(now.state), current_mode,
           (unsigned long)ntohl(now.loaded), (unsigned long)ntohl(now.size), (unsigned long)ntohl(now.pos_ms),
           (unsigned long)ntohl(now.dur_ms), atomic_load(&loads), atomic_load(&underruns),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void ext_music_start(esp_netif_t *ap, const char *pass)
{
    ap_netif = ap;
    password = pass;
    decode_buffers_t *buf = heap_caps_malloc(sizeof(*buf), MALLOC_CAP_SPIRAM);
    if (!buf) {
        printf(PREFIX "ext_music player=no_memory\n");
        return;
    }
    lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(lock ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(player_task, "ext_music", 4096, buf, 4, &player) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(receiver_task, "ext_records", 5120, NULL, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
