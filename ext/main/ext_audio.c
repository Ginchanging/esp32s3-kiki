#include "ext_audio.h"

#include <math.h>
#include <stdatomic.h>
#include "driver/i2s_std.h"
#include "kiki_ext_protocol.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define SAMPLE_HZ 16000
#define TONE_HZ 660
#define CHUNK 160

/* One I2S channel at a time: the tone and the song share GPIO 4/5/6. */
static atomic_bool busy;
/* The main board's volume level (KIKI_EXT_VOLUME_DEFAULT = the original loudness). */
static atomic_int volume = KIKI_EXT_VOLUME_DEFAULT;

void ext_audio_set_volume(int level)
{
    if (level >= 0 && level < KIKI_EXT_VOLUME_LEVELS) atomic_store(&volume, level);
}

int ext_audio_volume(void)
{
    return atomic_load(&volume);
}

/* (percent / 50)^2: 50 % = 1.0 (unchanged), 100 % = 4.0 (+12 dB), 25 % = 0.25 (-12 dB).
 * Loudness feels roughly logarithmic, so the square spreads the steps more evenly than a line. */
static float volume_gain(void)
{
    float x = (float)atomic_load(&volume) / KIKI_EXT_VOLUME_DEFAULT;
    return x * x;
}

static esp_err_t open_tx(i2s_chan_handle_t *tx)
{
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    channel.auto_clear = true;
    esp_err_t err = i2s_new_channel(&channel, tx, NULL);
    if (err != ESP_OK) return err;
    const i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = GPIO_NUM_4, .ws = GPIO_NUM_5,
                     .dout = GPIO_NUM_6, .din = I2S_GPIO_UNUSED},
    };
    err = i2s_channel_init_std_mode(*tx, &config);
    if (err == ESP_OK) err = i2s_channel_enable(*tx);
    if (err != ESP_OK) {
        i2s_del_channel(*tx);
        *tx = NULL;
    }
    return err;
}

static void close_tx(i2s_chan_handle_t tx)
{
    vTaskDelay(pdMS_TO_TICKS(200)); /* let the DMA drain before the clocks stop */
    i2s_channel_disable(tx);
    i2s_del_channel(tx);
}

/* Every sound passes through here, so the volume applies to all of them, even mid-song. */
static esp_err_t write_chunk(i2s_chan_handle_t tx, int16_t buffer[CHUNK][2])
{
    float gain = volume_gain();
    if (gain != 1.0f) {
        for (int n = 0; n < CHUNK; ++n) {
            float v = buffer[n][0] * gain;
            buffer[n][0] = buffer[n][1] = (int16_t)(v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v);
        }
    }
    size_t written;
    esp_err_t err = i2s_channel_write(tx, buffer, sizeof(int16_t[CHUNK][2]), &written, 250);
    return err == ESP_OK && written != sizeof(int16_t[CHUNK][2]) ? ESP_ERR_TIMEOUT : err;
}

esp_err_t ext_play_test_tone(void)
{
    if (atomic_exchange(&busy, true)) return ESP_ERR_INVALID_STATE;
    i2s_chan_handle_t tx = NULL;
    esp_err_t err = open_tx(&tx);
    if (err == ESP_OK) {
        const int samples = SAMPLE_HZ * 180 / 1000;
        int16_t buffer[CHUNK][2];
        /* Fade the edges. Identical left and right work with any module slot strap. */
        for (int start = 0; start <= samples && err == ESP_OK; start += CHUNK) {
            for (int n = 0; n < CHUNK; ++n) {
                int i = start + n;
                int edge = i < samples / 2 ? i : samples - i;
                float gain = edge <= 0 ? 0.0f : edge < CHUNK ? (float)edge / CHUNK : 1.0f;
                int16_t sample = (int16_t)(900.0f * gain * sinf(i * (6.2831853f * TONE_HZ / SAMPLE_HZ)));
                buffer[n][0] = buffer[n][1] = sample;
            }
            err = write_chunk(tx, buffer);
        }
        close_tx(tx);
    }
    atomic_store(&busy, false);
    return err;
}

/* Twinkle, Twinkle, Little Star (traditional). MIDI note, length in beats. */
static const uint8_t SONG[][2] = {
    {72, 1}, {72, 1}, {79, 1}, {79, 1}, {81, 1}, {81, 1}, {79, 2},
    {77, 1}, {77, 1}, {76, 1}, {76, 1}, {74, 1}, {74, 1}, {72, 2},
    {79, 1}, {79, 1}, {77, 1}, {77, 1}, {76, 1}, {76, 1}, {74, 2},
    {79, 1}, {79, 1}, {77, 1}, {77, 1}, {76, 1}, {76, 1}, {74, 2},
    {72, 1}, {72, 1}, {79, 1}, {79, 1}, {81, 1}, {81, 1}, {79, 2},
    {77, 1}, {77, 1}, {76, 1}, {76, 1}, {74, 1}, {74, 1}, {72, 2},
};
#define BEAT_MS 420
#define SONG_PEAK 2800.0f

/* Music-box voice: quick attack, exponential decay, a short fade at the end of
 * each note so consecutive notes never click. */
static esp_err_t play_note(i2s_chan_handle_t tx, int midi, int beats)
{
    const int samples = SAMPLE_HZ * BEAT_MS * beats / 1000;
    const int attack = SAMPLE_HZ * 4 / 1000, release = SAMPLE_HZ * 15 / 1000;
    const float step = 6.2831853f * 440.0f * powf(2.0f, (midi - 69) / 12.0f) / SAMPLE_HZ;
    const float decay = expf(-1.0f / (0.35f * SAMPLE_HZ));
    float level = 1.0f, phase = 0.0f;
    int16_t buffer[CHUNK][2];
    esp_err_t err = ESP_OK;
    for (int start = 0; start < samples && err == ESP_OK; start += CHUNK) {
        for (int n = 0; n < CHUNK; ++n) {
            int i = start + n;
            float gain = 0.0f;
            if (i < samples) {
                gain = level;
                if (i < attack) gain *= (float)i / attack;
                if (samples - i < release) gain *= (float)(samples - i) / release;
                level *= decay;
            }
            float voice = sinf(phase) + 0.3f * sinf(2.0f * phase) + 0.1f * sinf(3.0f * phase);
            phase += step;
            if (phase > 6.2831853f) phase -= 6.2831853f;
            buffer[n][0] = buffer[n][1] = (int16_t)(SONG_PEAK / 1.4f * gain * voice);
        }
        err = write_chunk(tx, buffer);
    }
    return err;
}

static void song_task(void *arg)
{
    (void)arg;
    i2s_chan_handle_t tx = NULL;
    if (open_tx(&tx) == ESP_OK) {
        esp_err_t err = ESP_OK;
        for (size_t i = 0; i < sizeof(SONG) / sizeof(SONG[0]) && err == ESP_OK; ++i) {
            err = play_note(tx, SONG[i][0], SONG[i][1]);
        }
        close_tx(tx);
    }
    atomic_store(&busy, false);
    vTaskDelete(NULL);
}

esp_err_t ext_start_song(void)
{
    if (atomic_exchange(&busy, true)) return ESP_ERR_INVALID_STATE;
    if (xTaskCreate(song_task, "ext_song", 4096, NULL, 3, NULL) != pdPASS) {
        atomic_store(&busy, false);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------ arcade sounds */

#define SFX_IDLE_MS 1500 /* keep the channel open this long after the last sound */
#define SFX_PEAK 2000.0f

enum { SFX_TICK = 1, SFX_CATCH, SFX_BONUS, SFX_MISS, SFX_WIN };

typedef struct {
    float hz;
    uint16_t ms;
} sfx_note_t;

static QueueHandle_t sfx_queue;

static bool sfx_waiting(void)
{
    return uxQueueMessagesWaiting(sfx_queue) > 0;
}

/* A short wooden click: a fast-decaying 1.9 kHz ping over a burst of noise (18 ms). */
static esp_err_t play_tick(i2s_chan_handle_t tx)
{
    int16_t buffer[CHUNK][2];
    const int samples = SAMPLE_HZ * 18 / 1000;
    uint32_t noise = 0x1234567u;
    esp_err_t err = ESP_OK;
    for (int start = 0; start < samples && err == ESP_OK; start += CHUNK) {
        for (int n = 0; n < CHUNK; ++n) {
            int i = start + n;
            float v = 0.0f;
            if (i < samples) {
                float t = (float)i / SAMPLE_HZ;
                noise = noise * 1664525u + 1013904223u;
                float white = (float)((noise >> 16) & 0xFFFF) / 32768.0f - 1.0f;
                v = 0.8f * sinf(6.2831853f * 1900.0f * t) * expf(-t / 0.004f) +
                    0.35f * white * expf(-t / 0.0015f);
            }
            buffer[n][0] = buffer[n][1] = (int16_t)(SFX_PEAK * 0.8f * v);
        }
        err = write_chunk(tx, buffer);
    }
    return err;
}

/* Chiptune notes: a soft square (sine + odd harmonics), 2 ms attack, 6 ms release. */
static esp_err_t play_notes(i2s_chan_handle_t tx, const sfx_note_t *notes, int count, float peak)
{
    int16_t buffer[CHUNK][2];
    float phase = 0.0f;
    int note = 0, at = 0, filled = 0;
    int length = SAMPLE_HZ * notes[0].ms / 1000;
    const int attack = SAMPLE_HZ * 2 / 1000, release = SAMPLE_HZ * 6 / 1000;
    esp_err_t err = ESP_OK;
    while (note < count && err == ESP_OK) {
        float gain = 1.0f;
        if (at < attack) gain = (float)at / attack;
        if (length - at < release) gain = (float)(length - at) / release;
        float voice = sinf(phase) + 0.25f * sinf(3.0f * phase) + 0.1f * sinf(5.0f * phase);
        phase += 6.2831853f * notes[note].hz / SAMPLE_HZ;
        if (phase > 6.2831853f) phase -= 6.2831853f;
        buffer[filled][0] = buffer[filled][1] = (int16_t)(peak / 1.35f * gain * voice);
        if (++at >= length && ++note < count) {
            at = 0;
            length = SAMPLE_HZ * notes[note].ms / 1000;
        }
        if (++filled == CHUNK || note >= count) {
            while (filled < CHUNK) buffer[filled][0] = buffer[filled][1] = 0, ++filled;
            err = write_chunk(tx, buffer);
            filled = 0;
            if (sfx_waiting()) break; /* a newer sound cuts this one short */
        }
    }
    return err;
}

static esp_err_t play_sfx(i2s_chan_handle_t tx, uint8_t sfx)
{
    static const sfx_note_t catch_notes[] = {{1046.5f, 30}, {1318.5f, 35}};
    static const sfx_note_t bonus_notes[] = {{1046.5f, 38}, {1318.5f, 38}, {1568.0f, 40}};
    static const sfx_note_t miss_notes[] = {{440.0f, 60}, {329.6f, 60}};
    static const sfx_note_t win_notes[] = {{1046.5f, 60}, {1318.5f, 60}, {1568.0f, 60}, {2093.0f, 60}};
    switch (sfx) {
    case SFX_TICK: return play_tick(tx);
    case SFX_CATCH: return play_notes(tx, catch_notes, 2, SFX_PEAK);
    case SFX_BONUS: return play_notes(tx, bonus_notes, 3, SFX_PEAK);
    case SFX_MISS: return play_notes(tx, miss_notes, 2, SFX_PEAK * 0.9f);
    case SFX_WIN: return play_notes(tx, win_notes, 4, SFX_PEAK);
    default: return ESP_OK;
    }
}

static void sfx_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint8_t sfx;
        xQueueReceive(sfx_queue, &sfx, portMAX_DELAY);
        if (atomic_exchange(&busy, true)) continue; /* the tone or the song owns the channel */
        i2s_chan_handle_t tx = NULL;
        if (open_tx(&tx) != ESP_OK) {
            atomic_store(&busy, false);
            continue;
        }
        esp_err_t err = ESP_OK;
        do {
            err = play_sfx(tx, sfx);
        } while (err == ESP_OK && xQueueReceive(sfx_queue, &sfx, pdMS_TO_TICKS(SFX_IDLE_MS)) == pdTRUE);
        close_tx(tx);
        atomic_store(&busy, false);
    }
}

void ext_trigger_sfx(uint8_t sfx)
{
    if (sfx < SFX_TICK || sfx > SFX_WIN) return;
    if (!sfx_queue) { /* only the UDP listener calls this */
        sfx_queue = xQueueCreate(1, sizeof(uint8_t));
        if (!sfx_queue) return;
        if (xTaskCreate(sfx_task, "ext_sfx", 3072, NULL, 4, NULL) != pdPASS) {
            vQueueDelete(sfx_queue);
            sfx_queue = NULL;
            return;
        }
    }
    xQueueOverwrite(sfx_queue, &sfx);
}
