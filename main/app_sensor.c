/* Dashboard source selection and status for the shared SHT3x driver. */
#include <inttypes.h>
#include <stdio.h>

#include "app.h"
#include "campus_net.h"
#include "esp_timer.h"
#include "kiki_peripherals.h"

typedef struct {
    uint64_t last_ok_ms;
    float temp_c, humidity;
    esp_err_t error;
    bool valid;
} sensor_reading_t;

/* Keep the latest reading from each board under the application state mutex. */
static struct {
    sensor_reading_t reading;
    uint8_t address;
    unsigned failures;
} main_sensor;
static sensor_reading_t extension_sensor;

static uint64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static const sensor_reading_t *selected_reading(void)
{
    return main_sensor.reading.valid || !campus_net_uses_hotspot() ? &main_sensor.reading : &extension_sensor;
}

static bool publish_reading(dash_state_t *st, uint64_t now)
{
    if (extension_sensor.valid && now >= extension_sensor.last_ok_ms &&
        now - extension_sensor.last_ok_ms >= KIKI_TEMP_STALE_MS) {
        extension_sensor.valid = false;
        extension_sensor.error = ESP_ERR_TIMEOUT;
    }
    const sensor_reading_t *reading = selected_reading();
    bool changed = st->sensor_valid != reading->valid ||
                   (reading->valid && (st->temp_c != reading->temp_c || st->humidity != reading->humidity));
    st->sensor_valid = reading->valid;
    if (reading->valid) {
        st->temp_c = reading->temp_c;
        st->humidity = reading->humidity;
    }
    return changed;
}

static void sensor_report(esp_err_t err, uint8_t address, unsigned failures, uint64_t now,
                          float temp, float humidity)
{
    dash_state_t *st = app_lock();
    if (err == ESP_OK) {
        main_sensor.reading = (sensor_reading_t){.last_ok_ms = now, .temp_c = temp,
                                                .humidity = humidity, .valid = true};
    } else if (failures >= 3) {
        main_sensor.reading.valid = false;
    }
    main_sensor.address = address;
    main_sensor.failures = failures;
    main_sensor.reading.error = err;
    app_unlock(publish_reading(st, now));
}

void sensor_task(void *arg)
{
    static const kiki_sensor_driver_t driver = {
        .report = sensor_report,
    };
    kiki_sensor_task((void *)&driver);
}

void app_sensor_remote_reset(void)
{
    dash_state_t *st = app_lock();
    extension_sensor = (sensor_reading_t){.error = ESP_ERR_NOT_FOUND};
    app_unlock(publish_reading(st, now_ms()));
}

void app_sensor_remote_sample(uint64_t at, float temp, float humidity)
{
    dash_state_t *st = app_lock();
    if (campus_net_uses_hotspot()) {
        if (at) {
            extension_sensor = (sensor_reading_t){.last_ok_ms = at, .temp_c = temp,
                                                 .humidity = humidity, .valid = true};
        } else {
            extension_sensor.valid = false;
            extension_sensor.error = ESP_ERR_NOT_FOUND;
        }
    }
    app_unlock(publish_reading(st, now_ms()));
}

void app_sensor_remote_poll(uint64_t now)
{
    dash_state_t *st = app_lock();
    app_unlock(publish_reading(st, now));
}

void app_sensor_print_status(const char *prefix)
{
    app_lock();
    const sensor_reading_t *selected = selected_reading();
    const bool local = selected == &main_sensor.reading;
    const sensor_reading_t reading = *selected;
    const unsigned address = local ? main_sensor.address : 0;
    const unsigned failures = local ? main_sensor.failures : 0;
    app_unlock(false);

    const uint64_t now = now_ms();
    const int64_t age = reading.last_ok_ms && now >= reading.last_ok_ms ?
                        (int64_t)((now - reading.last_ok_ms) / 1000) : -1;
    printf("%ssensor valid=%d addr=0x%02x sda=%d scl=%d temp_c=%.1f humidity=%.1f failures=%u "
           "age=%" PRId64 " err=%s source=%s\n", prefix, reading.valid, address, SENSOR_GPIO_SDA, SENSOR_GPIO_SCL,
           reading.temp_c, reading.humidity, failures, age, esp_err_to_name(reading.error),
           local ? "local" : "extension");
}
