/* Dashboard source selection and status for the shared SHT3x driver. */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "campus_net.h"
#include "esp_timer.h"
#include "kiki_peripherals.h"

/* Diagnostics share the application state mutex. */
static struct {
    uint8_t address;
    unsigned failures;
    uint64_t last_ok_ms;
    esp_err_t error;
} diag;

bool app_local_sensors_enabled(void)
{
    return !campus_net_uses_hotspot();
}

static bool set_reading(dash_state_t *st, uint64_t at, float temp, float humidity)
{
    bool valid = at != 0;
    bool changed = st->sensor_valid != valid ||
                   (valid && (st->temp_c != temp || st->humidity != humidity));
    st->sensor_valid = valid;
    if (valid) {
        st->temp_c = temp;
        st->humidity = humidity;
        diag.last_ok_ms = at;
    }
    return changed;
}

static void sensor_report(esp_err_t err, uint8_t address, unsigned failures, uint64_t now,
                          float temp, float humidity)
{
    dash_state_t *st = app_lock();
    bool changed = false;
    if (app_local_sensors_enabled()) {
        if (err == ESP_OK) {
            changed = set_reading(st, now, temp, humidity);
        } else if (failures >= 3) {
            changed = set_reading(st, 0, 0, 0);
        }
        diag.address = address;
        diag.failures = failures;
        diag.error = err;
    }
    app_unlock(changed);
}

void sensor_task(void *arg)
{
    static const kiki_sensor_driver_t driver = {
        .enabled = app_local_sensors_enabled, .report = sensor_report,
    };
    kiki_sensor_task((void *)&driver);
}

void app_sensor_source_reset(bool remote)
{
    dash_state_t *st = app_lock();
    bool changed = false;
    if (remote != app_local_sensors_enabled()) {
        changed = set_reading(st, 0, 0, 0);
        memset(&diag, 0, sizeof(diag));
    }
    app_unlock(changed);
}

void app_sensor_remote_sample(uint64_t at, float temp, float humidity)
{
    dash_state_t *st = app_lock();
    bool changed = false;
    if (!app_local_sensors_enabled()) {
        changed = set_reading(st, at, temp, humidity);
        diag.error = at ? ESP_OK : ESP_ERR_NOT_FOUND;
    }
    app_unlock(changed);
}

void app_sensor_remote_poll(uint64_t now)
{
    dash_state_t *st = app_lock();
    bool stale = !app_local_sensors_enabled() && st->sensor_valid &&
                 now >= diag.last_ok_ms && now - diag.last_ok_ms >= KIKI_TEMP_STALE_MS;
    if (stale) {
        set_reading(st, 0, 0, 0);
        diag.error = ESP_ERR_TIMEOUT;
    }
    app_unlock(stale);
}

void app_sensor_print_status(const char *prefix)
{
    dash_state_t *st = app_lock();
    bool valid = st->sensor_valid, local = app_local_sensors_enabled();
    float temp_c = st->temp_c, humidity = st->humidity;
    unsigned address = diag.address, failures = diag.failures;
    esp_err_t err = diag.error;
    uint64_t now = esp_timer_get_time() / 1000;
    int64_t age = diag.last_ok_ms && now >= diag.last_ok_ms ? (int64_t)((now - diag.last_ok_ms) / 1000) : -1;
    app_unlock(false);
    printf("%ssensor valid=%d addr=0x%02x sda=%d scl=%d temp_c=%.1f humidity=%.1f failures=%u "
           "age=%" PRId64 " err=%s source=%s\n", prefix, valid, address, SENSOR_GPIO_SDA, SENSOR_GPIO_SCL,
           temp_c, humidity, failures, age, esp_err_to_name(err), local ? "local" : "extension");
}
