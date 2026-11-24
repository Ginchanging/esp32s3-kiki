#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define SENSOR_GPIO_SDA 13
#define SENSOR_GPIO_SCL 14
#define RADAR_GPIO_RX 21

#define KIKI_TEMP_STALE_MS 16000

typedef struct {
    bool (*enabled)(void);
    void (*report)(esp_err_t err, uint8_t addr, unsigned failures, uint64_t now,
                   float temp_c, float humidity);
} kiki_sensor_driver_t;

typedef struct {
    bool (*enabled)(void);
    void (*report)(esp_err_t err, int baud, uint64_t now, int distance_cm);
} kiki_radar_driver_t;

void kiki_sensor_task(void *driver);
void kiki_radar_task(void *driver);
