#ifndef AQI_HISTORY_H
#define AQI_HISTORY_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define AQI_HISTORY_WINDOW_MINUTES 1440U
#define AQI_HISTORY_MIN_VALID_MINUTES 960U

typedef struct {
    float pm25_average;
    float pm10_average;
    uint16_t valid_minutes;
} aqi_history_average_t;

/* Load timestamped readings from LittleFS, keeping only the trailing 24 hours. */
esp_err_t aqi_history_init(uint32_t now_epoch);

/* Add this minute's reading; valid readings are persisted in a separate ring. */
esp_err_t aqi_history_add(
    uint32_t timestamp_epoch,
    uint16_t pm25,
    uint16_t pm10,
    bool valid);

/* Return the mean over valid readings in the trailing window. */
esp_err_t aqi_history_get_average(
    uint32_t now_epoch,
    aqi_history_average_t *average);

#endif
