/* Kiki's records on the main board. The fetch task reads the library from the hub and streams a
 * song straight from the hub to the extension (KEXM over TCP), 4 KiB at a time: no song is ever
 * held here. The extension task asks the extension what it is doing (KEXM over UDP) and repeats
 * pause / resume / stop until the answer agrees, so a lost packet only delays a command.
 * Requests come from the UI (dash_ui_set_player_cb) and the PLAY serial command. */
#include <errno.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "campus_net.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "kiki_ext_protocol.h"
#include "kiki_ext_wifi_auth.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"

#define LIBRARY_URL DASH_HUB_BASE "/api/device/music/library"
#define TRACK_URL DASH_HUB_BASE "/api/device/music/track/%s"
#define LIBRARY_PERIOD_MS (30 * 60 * 1000)
#define LIBRARY_RETRY_MS 60000
#define BUSY_POLL_MS 500         /* status while a song is in hand or a command waits */
#define IDLE_POLL_MS 2000
#define OLD_AFTER_MISSES 4       /* unanswered KEXM while sensor polls work = old extension firmware */
#define STREAM_LIMIT_MS 300000
#define REPLY_WAIT_MS 400
#define STREAM_RETRY_MS 1000
#define STREAM_CHUNK 4096
#define RECORDS_STACK 8192      /* in PSRAM; the high-water mark is printed after each load */

extern const char hub_pem_start[] asm("_binary_hub_pem_start");

_Static_assert((int)DASH_PLAY_ERROR == (int)KIKI_EXT_MUSIC_ERROR && (int)DASH_PLAY_PAUSED == (int)KIKI_EXT_MUSIC_PAUSED,
               "player states must match the extension's");

typedef enum { WANT_NONE, WANT_PLAY, WANT_PAUSE, WANT_STOP } want_t;

/* Under app_lock: the library's files and the song to send. */
static dash_track_file_t files[DASH_PLAYER_TRACKS];
static struct {
    uint32_t seq;   /* bumped by every new request; a stream stops when it changes */
    uint32_t taken; /* the seq the fetch task started */
    int64_t retry_at_ms; /* time of the single retry for this request, or zero */
    bool acked;     /* the extension accepted the current seq */
    bool streaming;
    char id[DASH_TRACK_ID_LEN + 1];
    dash_track_file_t file;
} load;
static atomic_int want = WANT_NONE;
static atomic_bool urgent, library_wanted = true;
static int64_t next_library_ms;
static struct {
    unsigned answers, misses, loads, failures, commands;
    const char *last_error;
} stats;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool main_ota_active(const dash_state_t *st)
{
    return st->ota.phase > DASH_OTA_IDLE && st->ota.phase < DASH_OTA_SUCCEEDED;
}

/* ------------------------------------------------------------ requests */

static void start_load_locked(dash_player_t *p, int index)
{
    p->requested = (int8_t)index;
    p->load_failed = false;
    ++load.seq;
    load.retry_at_ms = 0;
    load.acked = false;
    memcpy(load.id, p->tracks[index].id, sizeof(load.id));
    load.file = files[index];
    atomic_store(&want, WANT_PLAY);
}

void app_player_request(dash_player_action_t action, int track)
{
    if (action == DASH_PLAYER_REFRESH) {
        atomic_store(&library_wanted, true);
        app_fetch_wake();
        return;
    }
    const bool ext_ota = app_ext_ota_active();
    dash_state_t *st = app_lock();
    dash_player_t *p = &st->player;
    const int shown = dash_player_shown(p);
    const dash_play_state_t s = dash_player_shown_state(p);
    const bool sounding = s == DASH_PLAY_PLAYING || s == DASH_PLAY_LOADING;
    const bool ota = ext_ota || main_ota_active(st);
    const bool available = p->link == DASH_PLAYER_READY && !ota && st->focus != DASH_FOCUS_SLEEP;
    if (!available && action != DASH_PLAYER_PAUSE && action != DASH_PLAYER_STOP) {
        app_unlock(false);
        return;
    }
    switch (action) {
    case DASH_PLAYER_PLAY:
        if (track < 0 || track >= p->count) break;
        if (track == shown && s == DASH_PLAY_PAUSED) atomic_store(&want, WANT_PLAY);
        else if (!(track == shown && sounding) || atomic_load(&want) == WANT_STOP) start_load_locked(p, track);
        break;
    case DASH_PLAYER_TOGGLE:
        if (sounding && dash_player_engaged(p)) atomic_store(&want, WANT_PAUSE);
        else if (s == DASH_PLAY_PAUSED && dash_player_engaged(p)) atomic_store(&want, WANT_PLAY);
        else if (p->count) start_load_locked(p, track >= 0 && track < p->count ? track : shown >= 0 ? shown : 0);
        break;
    case DASH_PLAYER_NEXT:
    case DASH_PLAYER_PREV: {
        int i = dash_player_step(p, shown, action == DASH_PLAYER_NEXT ? 1 : -1);
        if (i >= 0) start_load_locked(p, i);
        break;
    }
    case DASH_PLAYER_PAUSE:
        if (atomic_load(&want) != WANT_STOP) atomic_store(&want, WANT_PAUSE);
        break;
    case DASH_PLAYER_RESUME:
        if (s == DASH_PLAY_PAUSED || atomic_load(&want) == WANT_PAUSE) atomic_store(&want, WANT_PLAY);
        break;
    case DASH_PLAYER_STOP:
        ++load.seq; /* a stream in progress stops */
        p->requested = -1;
        p->load_failed = false;
        atomic_store(&want, WANT_STOP);
        break;
    default:
        break;
    }
    p->changed_at = time(NULL);
    dash_player_now_playing(p, &st->mac_music, time(NULL), &st->music);
    app_unlock(true);
    atomic_store(&urgent, true);
    app_ext_wake();
    app_fetch_wake(); /* a new record to send */
}

void app_player_chime(void)
{
    int expect = WANT_PLAY;
    if (atomic_compare_exchange_strong(&want, &expect, WANT_PAUSE)) atomic_store(&urgent, true);
}

/* ------------------------------------------------------------ fetch task: library + streaming */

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

static uint32_t read_reply(int fd, const char *password, const uint8_t challenge[KIKI_EXT_MUSIC_CHALLENGE])
{
    kiki_ext_music_reply_auth_t in;
    memcpy(in.challenge, challenge, KIKI_EXT_MUSIC_CHALLENGE);
    if (!recv_all(fd, &in.reply, sizeof(in.reply)) || ntohl(in.reply.magic) != KIKI_EXT_MUSIC_MAGIC ||
        !kiki_ext_wifi_auth(password, &in, offsetof(kiki_ext_music_reply_auth_t, reply.auth), in.reply.auth, true)) {
        return UINT32_MAX;
    }
    return ntohl(in.reply.status);
}

static bool current_seq(uint32_t seq)
{
    app_lock();
    bool same = load.seq == seq;
    app_unlock(false);
    return same && campus_net_uses_hotspot() && campus_net_online() && !campus_net_route_pending();
}

static bool can_retry(const char *error)
{
    return !strcmp(error, "ext_send") || !strcmp(error, "ext_hash") || !strcmp(error, "ext_hash_engine") ||
           !strcmp(error, "ext_timeout") || !strcmp(error, "ext_final") || !strcmp(error, "hub_truncated");
}

static void fetch_library(const char *token, char *scratch, int capacity)
{
    int len = 0;
    int status = app_hub_json(LIBRARY_URL, token, NULL, scratch, capacity, &len);
    dash_state_t *st = app_lock();
    const bool pending = st->player.requested >= 0;
    bool ok = status == 200 && dash_player_parse_library(&st->player, files, scratch, (size_t)len);
    if (ok && pending && st->player.requested < 0) {
        ++load.seq;
        atomic_store(&want, WANT_STOP);
    }
    if (!ok) st->player.lib_failed = true;
    dash_player_now_playing(&st->player, &st->mac_music, time(NULL), &st->music);
    unsigned count = st->player.count;
    app_unlock(true);
    next_library_ms = now_ms() + (ok ? LIBRARY_PERIOD_MS : LIBRARY_RETRY_MS);
    printf("dash: records library %s http=%d tracks=%u\n", ok ? "ok" : "failed", status, ok ? count : 0u);
}

/* One song, hub -> extension. NULL once the extension accepted it (or already had it). */
static const char *stream(const char *token, uint32_t seq, const char *id, const dash_track_file_t *file,
                          char *scratch, int capacity)
{
    if (!current_seq(seq)) return "superseded";
    char password[64];
    if (!campus_net_copy_hotspot_password(password)) return "no_password";
    kiki_ext_music_header_auth_t out = {.header = {.magic = htonl(KIKI_EXT_MUSIC_MAGIC),
                                                   .version = htonl(KIKI_EXT_MUSIC_VERSION),
                                                   .size = htonl(file->bytes)}};
    memcpy(out.header.sha256, file->sha256, sizeof(out.header.sha256));
    const char *error = NULL;
    esp_http_client_handle_t client = NULL;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(KIKI_EXT_MUSIC_PORT),
                                   .sin_addr.s_addr = inet_addr(KIKI_EXT_IP)};
    const struct timeval wait = {.tv_sec = 15};
    uint32_t status = UINT32_MAX;
    if (fd < 0) {
        error = "socket";
    } else if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)) != 0 ||
               setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait)) != 0 ||
               connect(fd, (const struct sockaddr *)&to, sizeof(to)) != 0) {
        error = "ext_connect"; /* an extension without records refuses here */
    } else if (!recv_all(fd, out.challenge, sizeof(out.challenge)) ||
               !kiki_ext_wifi_auth(password, &out, offsetof(kiki_ext_music_header_auth_t, header.auth),
                                   out.header.auth, false)) {
        error = "ext_handshake";
    } else if (!current_seq(seq)) {
        error = "superseded";
    } else if (!send_all(fd, &out.header, sizeof(out.header))) {
        error = "ext_handshake";
    } else {
        status = read_reply(fd, password, out.challenge);
        if (status == KIKI_EXT_MUSIC_OK || status == KIKI_EXT_MUSIC_SAME) {
            app_lock();
            if (load.seq == seq) load.acked = true;
            app_unlock(false);
        }
        if (status == KIKI_EXT_MUSIC_NO_MEMORY) error = "ext_memory";
        else if (status != KIKI_EXT_MUSIC_OK && status != KIKI_EXT_MUSIC_SAME) error = "ext_refused";
    }
    if (!error && !current_seq(seq)) error = "superseded";
    if (!error && status == KIKI_EXT_MUSIC_OK) {
        char url[128], auth[96];
        snprintf(url, sizeof(url), TRACK_URL, id);
        esp_http_client_config_t cfg = {.url = url, .cert_pem = hub_pem_start, .common_name = DASH_HUB_CN,
                                        .timeout_ms = 15000, .buffer_size = DASH_HTTP_RX_BUF,
                                        .disable_auto_redirect = true};
        client = esp_http_client_init(&cfg);
        if (!client) {
            error = "memory";
        } else {
            snprintf(auth, sizeof(auth), "Bearer %s", token);
            esp_http_client_set_header(client, "Authorization", auth);
            mbedtls_platform_zeroize(auth, sizeof(auth));
            if (esp_http_client_open(client, 0) != ESP_OK) {
                error = "hub_transport";
            } else if (esp_http_client_fetch_headers(client) != file->bytes ||
                       esp_http_client_get_status_code(client) != 200 ||
                       esp_http_client_is_chunked_response(client)) {
                error = "hub_length";
            }
        }
        const int64_t started = now_ms();
        const int chunk = capacity < 4096 ? capacity : 4096;
        for (uint32_t sent = 0; !error && sent < file->bytes;) {
            if (!current_seq(seq)) {
                error = "superseded";
                break;
            }
            int want_bytes = file->bytes - sent < (uint32_t)chunk ? (int)(file->bytes - sent) : chunk;
            int n = esp_http_client_read(client, scratch, want_bytes);
            if (n <= 0) error = "hub_truncated";
            else if (!current_seq(seq)) error = "superseded";
            else if (!send_all(fd, scratch, (size_t)n)) error = "ext_send";
            else if (now_ms() - started > STREAM_LIMIT_MS) error = "timeout";
            else sent += (uint32_t)n;
        }
        if (!error) {
            status = read_reply(fd, password, out.challenge);
            switch (status) {
            case KIKI_EXT_MUSIC_OK: break;
            case KIKI_EXT_MUSIC_HASH: error = "ext_hash"; break;
            case KIKI_EXT_MUSIC_HASH_ENGINE: error = "ext_hash_engine"; break;
            case KIKI_EXT_MUSIC_TIMEOUT: error = "ext_timeout"; break;
            case KIKI_EXT_MUSIC_BAD_FILE: error = "ext_bad_file"; break;
            default: error = "ext_final"; break;
            }
        }
    }
    if (client) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
    mbedtls_platform_zeroize(password, sizeof(password));
    if (fd >= 0) close(fd);
    return error;
}

/* Under app_lock: a load ended (in the records task, or at once if it never started). */
static void finish_load(uint32_t seq, const char *id, const char *error)
{
    dash_state_t *st = app_lock();
    load.streaming = false;
    if (load.seq == seq) {
        stats.last_error = error;
        if (error) {
            ++stats.failures;
            const int track = dash_player_find(&st->player, id);
            if (track >= 0 && !load.retry_at_ms && atomic_load(&want) == WANT_PLAY &&
                st->focus != DASH_FOCUS_SLEEP && can_retry(error)) {
                ++load.seq;
                load.acked = false;
                load.retry_at_ms = now_ms() + STREAM_RETRY_MS;
                st->player.requested = (int8_t)track;
                printf("dash: records retry scheduled\n");
            } else {
                st->player.requested = -1;
                st->player.load_failed = true;
                atomic_store(&want, WANT_STOP);
            }
            dash_player_now_playing(&st->player, &st->mac_music, time(NULL), &st->music);
        }
    }
    app_unlock(error != NULL);
}

/* The song being sent. Written by the fetch task only while no load is streaming. */
static struct {
    uint32_t seq;
    char id[DASH_TRACK_ID_LEN + 1];
    dash_track_file_t file;
    char token[80];
} job;
static TaskHandle_t records;

/* Streams one song per notification, so the fetch task keeps polling the hub and
 * sending Mi taps for the half minute a song takes. Sockets, TLS and the state
 * mutex only: it never touches flash, so its stack can live in PSRAM. */
static void records_task(void *unused)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        char *chunk = app_malloc_prefer_psram(STREAM_CHUNK);
        const char *error = chunk ? stream(job.token, job.seq, job.id, &job.file, chunk, STREAM_CHUNK) : "memory";
        free(chunk);
        mbedtls_platform_zeroize(job.token, sizeof(job.token));
        printf("dash: records load %s stack_free=%u\n", error ? error : "ok",
               (unsigned)uxTaskGetStackHighWaterMark(NULL));
        finish_load(job.seq, job.id, error);
        app_fetch_wake(); /* a newer request may have waited for this one to stop */
    }
}

void app_player_fetch(const char *token, char *scratch, int capacity)
{
    bool ota = main_ota_active(app_lock());
    app_unlock(false);
    if (ota || app_ext_ota_active()) return;
    if (atomic_exchange(&library_wanted, false) || now_ms() >= next_library_ms) fetch_library(token, scratch, capacity);
    dash_state_t *st = app_lock();
    if (load.streaming || load.seq == load.taken || st->player.requested < 0 || now_ms() < load.retry_at_ms) {
        app_unlock(false);
        return;
    }
    const uint32_t seq = load.seq;
    job.seq = seq;
    job.file = load.file;
    memcpy(job.id, load.id, sizeof(job.id));
    load.taken = seq;
    load.streaming = true;
    ++stats.loads;
    app_unlock(false);
    printf("dash: records load id=%s bytes=%lu\n", job.id, (unsigned long)job.file.bytes);
    if (!records && xTaskCreatePinnedToCoreWithCaps(records_task, "records", RECORDS_STACK, NULL, 2, &records, 0,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        records = NULL;
        printf("dash: records load task_memory\n");
        finish_load(seq, job.id, "task_memory");
        return;
    }
    snprintf(job.token, sizeof(job.token), "%s", token);
    xTaskNotifyGive(records);
}

bool app_player_wait_stream_end(int timeout_ms)
{
    for (int waited = 0;; waited += 50) {
        app_lock();
        const bool streaming = load.streaming;
        app_unlock(false);
        if (!streaming) return true;
        if (waited >= timeout_ms) return false;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

/* ------------------------------------------------------------ extension task: status + control */

static int send_query(uint32_t command, uint32_t *nonce)
{
    int fd = app_ext_open_gateway();
    if (fd < 0) return -1;
    const kiki_ext_request_t request = {.magic = htonl(KIKI_EXT_MUSIC_MAGIC), .nonce = esp_random(),
                                        .command = htonl(command)};
    if (send(fd, &request, sizeof(request), MSG_DONTWAIT) != sizeof(request)) {
        close(fd);
        return -1;
    }
    *nonce = request.nonce;
    return fd;
}

static bool active_state(uint32_t state)
{
    return state == KIKI_EXT_MUSIC_LOADING || state == KIKI_EXT_MUSIC_PLAYING || state == KIKI_EXT_MUSIC_PAUSED;
}

static uint32_t command_for(uint32_t state, bool load_pending)
{
    switch (atomic_load(&want)) {
    case WANT_PAUSE:
        return KIKI_EXT_MUSIC_PAUSE;
    case WANT_PLAY:
        return state == KIKI_EXT_MUSIC_PAUSED && !load_pending ? KIKI_EXT_MUSIC_RESUME : KIKI_EXT_MUSIC_STATUS;
    case WANT_STOP:
        return KIKI_EXT_MUSIC_STOP;
    default:
        return KIKI_EXT_MUSIC_STATUS;
    }
}

static void note_reply(bool linked, bool sensor_ok, uint32_t command, const kiki_ext_music_t *reply)
{
    const bool ext_ota = app_ext_ota_active();
    dash_state_t *st = app_lock();
    dash_player_t *p = &st->player;
    const uint8_t old_link = p->link, old_state = p->state;
    const int8_t old_current = p->current;
    if (!reply) {
        stats.misses = linked && sensor_ok ? stats.misses + 1 : 0;
        if (!linked || !sensor_ok) p->link = DASH_PLAYER_NO_SPEAKER;
        else if (stats.misses >= OLD_AFTER_MISSES && p->link != DASH_PLAYER_READY) p->link = DASH_PLAYER_OLD_SPEAKER;
        else if (stats.misses >= OLD_AFTER_MISSES * 3) p->link = DASH_PLAYER_NO_SPEAKER; /* it was READY: gone */
    } else {
        if (command != KIKI_EXT_MUSIC_STATUS) ++stats.commands;
        ++stats.answers;
        stats.misses = 0;
        const uint32_t state = ntohl(reply->state);
        static const uint8_t zero[8];
        if (memcmp(reply->id, zero, sizeof(zero))) app_hex(reply->id, sizeof(reply->id), p->speaker_id);
        else p->speaker_id[0] = '\0';
        p->link = DASH_PLAYER_READY;
        p->state = (uint8_t)(state <= KIKI_EXT_MUSIC_ERROR ? state : KIKI_EXT_MUSIC_IDLE);
        p->current = (int8_t)dash_player_find(p, p->speaker_id);
        p->pos_ms = ntohl(reply->pos_ms);
        p->dur_ms = ntohl(reply->dur_ms);
        const uint32_t size = ntohl(reply->size), got = ntohl(reply->loaded);
        p->loaded_pct = (uint8_t)(size ? (uint64_t)(got < size ? got : size) * 100 / size : 0);
        p->updated_at = time(NULL);
        if (p->state != old_state || p->current != old_current) p->changed_at = p->updated_at;
        const bool active = active_state(state);
        if (p->requested >= 0 && load.acked && !strcmp(p->speaker_id, load.id) &&
            (active || state == KIKI_EXT_MUSIC_ENDED)) p->requested = -1;
        const bool ota = ext_ota || main_ota_active(st);
        if (ota && (active || p->requested >= 0) && atomic_load(&want) != WANT_STOP) {
            ++load.seq;
            p->requested = -1;
            atomic_store(&want, WANT_STOP);
        }
        if (st->focus == DASH_FOCUS_SLEEP && (active || p->requested >= 0) && atomic_load(&want) != WANT_STOP) {
            atomic_store(&want, WANT_PAUSE);
        }
        const int target = atomic_load(&want);
        if (state == KIKI_EXT_MUSIC_ERROR && !load.streaming && load.seq == load.taken && target == WANT_PLAY) {
            p->requested = -1;
            p->load_failed = true;
            atomic_store(&want, WANT_NONE);
        }
        if (target == WANT_STOP && command == KIKI_EXT_MUSIC_STOP && !active && !load.streaming) {
            atomic_store(&want, WANT_NONE);
        }
        /* Played to the end: the next record (the list repeats). */
        if (state == KIKI_EXT_MUSIC_ENDED && p->requested < 0 && !load.streaming && target == WANT_PLAY) {
            if (ota || st->focus == DASH_FOCUS_SLEEP || !p->count) atomic_store(&want, WANT_NONE);
            else start_load_locked(p, dash_player_step(p, p->current, 1));
        }
    }
    dash_player_now_playing(p, &st->mac_music, time(NULL), &st->music);
    app_unlock(reply != NULL || old_link != p->link);
}

void app_player_ext_tick(bool cycle, bool linked, bool sensor_ok)
{
    static int fd = -1;
    static uint32_t nonce, command;
    static int64_t next_ms, expires_ms;
    const bool hurry = atomic_exchange(&urgent, false);
    if (!cycle && !hurry) return;
    const int64_t now = now_ms();
    if (fd >= 0) {
        union { kiki_ext_music_t music; uint8_t bytes[sizeof(kiki_ext_music_t) + 1]; } in;
        int n = linked ? recv(fd, in.bytes, sizeof(in.bytes), MSG_DONTWAIT) : -1;
        const bool answered = n == sizeof(in.music) && in.music.magic == htonl(KIKI_EXT_MUSIC_MAGIC) &&
                              in.music.nonce == nonce;
        if (!answered && linked && now < expires_ms && (n >= 0 || errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (hurry) atomic_store(&urgent, true);
            return;
        }
        close(fd);
        fd = -1;
        note_reply(linked, sensor_ok, command, answered ? &in.music : NULL);
    }
    if (!hurry && now < next_ms) return;
    dash_state_t *st = app_lock();
    const dash_player_t *p = &st->player;
    command = command_for(p->state, p->requested >= 0 && !load.acked);
    const bool busy = p->requested >= 0 || (linked && active_state(p->state)) || atomic_load(&want) == WANT_STOP;
    app_unlock(false);
    next_ms = now + (busy ? BUSY_POLL_MS : IDLE_POLL_MS);
    if (linked) fd = send_query(command, &nonce);
    if (fd < 0) note_reply(linked, sensor_ok, command, NULL);
    else expires_ms = now + REPLY_WAIT_MS;
}

void app_player_print_status(const char *prefix)
{
    dash_state_t *st = app_lock();
    const dash_player_t *p = &st->player;
    printf("%splayer link=%u state=%u tracks=%u lib_ok=%d current=%d requested=%d want=%d pos_ms=%lu dur_ms=%lu "
           "loaded_pct=%u loads=%u failures=%u last_error=%s answers=%u misses=%u commands=%u\n",
           prefix, p->link, p->state, p->count, p->lib_ok, p->current, p->requested, atomic_load(&want),
           (unsigned long)p->pos_ms, (unsigned long)p->dur_ms, p->loaded_pct, stats.loads, stats.failures,
           stats.last_error ? stats.last_error : "none", stats.answers, stats.misses, stats.commands);
    app_unlock(false);
}
