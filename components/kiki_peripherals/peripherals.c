#include "kiki_peripherals.h"

#include "dash_sit.h"
#include "sht3x.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SENSOR_PERIOD_MS 5000
#define SENSOR_MAX_FAILURES 3
#define SENSOR_TIMEOUT_MS 50
#define RADAR_UART UART_NUM_1

static uint64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static esp_err_t sensor_attach(i2c_master_bus_handle_t bus, i2c_master_dev_handle_t *dev,
                               uint8_t *address)
{
    const uint8_t addresses[] = {0x44, 0x45};
    esp_err_t last = ESP_ERR_NOT_FOUND;
    for (unsigned i = 0; i < sizeof(addresses); ++i) {
        esp_err_t err = i2c_master_probe(bus, addresses[i], SENSOR_TIMEOUT_MS);
        if (err != ESP_OK) {
            if (err != ESP_ERR_NOT_FOUND) last = err;
            continue;
        }
        i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addresses[i],
            .scl_speed_hz = 100000,
        };
        err = i2c_master_bus_add_device(bus, &cfg, dev);
        if (err != ESP_OK) return err;
        const uint8_t reset[] = {0x30, 0xa2};
        err = i2c_master_transmit(*dev, reset, sizeof(reset), SENSOR_TIMEOUT_MS);
        vTaskDelay(pdMS_TO_TICKS(20)); /* >=10 ms even with an unfavourable tick phase */
        if (err == ESP_OK) {
            *address = addresses[i];
            return ESP_OK;
        }
        i2c_master_bus_rm_device(*dev);
        *dev = NULL;
        last = err;
    }
    return last;
}

static esp_err_t sensor_read(i2c_master_dev_handle_t dev, float *temp_c, float *humidity)
{
    const uint8_t measure[] = {0x24, 0x00};
    esp_err_t err = i2c_master_transmit(dev, measure, sizeof(measure), SENSOR_TIMEOUT_MS);
    if (err != ESP_OK) return err;
    /* Max high-repeatability conversion is 15.5 ms; allow tick phase as well. */
    vTaskDelay(pdMS_TO_TICKS(30));
    uint8_t frame[6];
    err = i2c_master_receive(dev, frame, sizeof(frame), SENSOR_TIMEOUT_MS);
    if (err != ESP_OK) return err;
    return sht3x_decode(frame, temp_c, humidity) ? ESP_OK : ESP_ERR_INVALID_CRC;
}

void kiki_sensor_task(void *arg)
{
    const kiki_sensor_driver_t *driver = arg;
    i2c_master_bus_handle_t bus = NULL;
    i2c_master_dev_handle_t dev = NULL;
    uint8_t address = 0;
    unsigned failures = 0;
    /* The dashboard's touch controller gets first choice of I²C controller. */
    vTaskDelay(pdMS_TO_TICKS(1000));
    for (;;) {
        if (driver->enabled && !driver->enabled()) {
            if (dev) i2c_master_bus_rm_device(dev);
            if (bus) i2c_del_master_bus(bus);
            bus = NULL;
            dev = NULL;
            address = 0;
            failures = 0;
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }
        esp_err_t err = ESP_OK;
        if (!bus) {
            const i2c_master_bus_config_t cfg = {
                .i2c_port = -1,
                .sda_io_num = SENSOR_GPIO_SDA,
                .scl_io_num = SENSOR_GPIO_SCL,
                .clk_source = I2C_CLK_SRC_DEFAULT,
                .glitch_ignore_cnt = 7,
                .flags.enable_internal_pullup = 1,
            };
            err = i2c_new_master_bus(&cfg, &bus);
        }
        if (err == ESP_OK && !dev) err = sensor_attach(bus, &dev, &address);
        float temp_c = 0, humidity = 0;
        if (err == ESP_OK) err = sensor_read(dev, &temp_c, &humidity);
        if (err == ESP_OK) failures = 0;
        else if (failures < UINT32_MAX) ++failures;
        driver->report(err, address, failures, now_ms(), temp_c, humidity);
        if (failures >= SENSOR_MAX_FAILURES) {
            if (dev) i2c_master_bus_rm_device(dev);
            dev = NULL;
            address = 0;
            if (bus) i2c_master_bus_reset(bus);
        }
        vTaskDelay(pdMS_TO_TICKS(SENSOR_PERIOD_MS));
    }
}

static esp_err_t start_uart(void)
{
    const uart_config_t cfg = {
        .baud_rate = DASH_LD2402_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_param_config(RADAR_UART, &cfg);
    if (err == ESP_OK) err = uart_driver_install(RADAR_UART, 512, 0, 0, NULL, 0);
    if (err != ESP_OK) return err;
    err = uart_set_pin(RADAR_UART, UART_PIN_NO_CHANGE, RADAR_GPIO_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err == ESP_OK) err = gpio_pullup_en(RADAR_GPIO_RX); /* idle high with the sensor unplugged */
    if (err != ESP_OK) uart_driver_delete(RADAR_UART);
    return err;
}

static esp_err_t receive_reports(const kiki_radar_driver_t *driver)
{
    dash_ld2402_t rx;
    dash_ld2402_start(&rx, now_ms());
    uint8_t buf[128];
    while (!driver->enabled || driver->enabled()) {
        int n = uart_read_bytes(RADAR_UART, buf, sizeof(buf), pdMS_TO_TICKS(100));
        if (n < 0) return ESP_FAIL;
        uint64_t now = now_ms();
        if (dash_ld2402_poll(&rx, now)) {
            int baud = dash_ld2402_baud(&rx);
            esp_err_t err = uart_set_baudrate(RADAR_UART, baud);
            if (err == ESP_OK) err = uart_flush_input(RADAR_UART);
            if (err != ESP_OK) return err;
            driver->report(ESP_OK, baud, now, -1);
            continue;
        }
        for (int i = 0; i < n; ++i) {
            int cm = dash_ld2402_feed(&rx, buf[i], now);
            if (cm >= 0) driver->report(ESP_OK, dash_ld2402_baud(&rx), now, cm);
        }
    }
    return ESP_OK;
}

void kiki_radar_task(void *arg)
{
    const kiki_radar_driver_t *driver = arg;
    for (;;) {
        if (driver->enabled && !driver->enabled()) {
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }
        esp_err_t err = start_uart();
        if (err == ESP_OK) {
            driver->report(ESP_OK, DASH_LD2402_BAUD, now_ms(), -1);
            err = receive_reports(driver);
            uart_driver_delete(RADAR_UART);
        }
        if (err != ESP_OK) driver->report(err, 0, now_ms(), -1);
        vTaskDelay(pdMS_TO_TICKS(err == ESP_OK ? 250 : 5000));
    }
}
