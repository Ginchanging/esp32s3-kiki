#include "ext_audio.h"

#include <math.h>
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SAMPLE_HZ 16000
#define TONE_HZ 660
#define CHUNK 160

esp_err_t ext_play_test_tone(void)
{
    i2s_chan_handle_t tx = NULL;
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    channel.auto_clear = true;
    esp_err_t err = i2s_new_channel(&channel, &tx, NULL);
    if (err != ESP_OK) return err;
    const i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = GPIO_NUM_4, .ws = GPIO_NUM_5,
                     .dout = GPIO_NUM_6, .din = I2S_GPIO_UNUSED},
    };
    err = i2s_channel_init_std_mode(tx, &config);
    if (err == ESP_OK) err = i2s_channel_enable(tx);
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
            size_t written;
            err = i2s_channel_write(tx, buffer, sizeof(buffer), &written, 250);
            if (err == ESP_OK && written != sizeof(buffer)) err = ESP_ERR_TIMEOUT;
        }
        if (err == ESP_OK) vTaskDelay(pdMS_TO_TICKS(200));
        i2s_channel_disable(tx);
    }
    i2s_del_channel(tx);
    return err;
}
