#ifndef AQI_DATA_H
#define AQI_DATA_H

#include <stdint.h>
#include <stdbool.h>

#define AQI_TIMESTAMP_LENGTH 26

typedef struct {
    char timestamp[AQI_TIMESTAMP_LENGTH];

    float pm25;
    float pm10;
    float pm25_average;
    float pm10_average;
    uint16_t valid_minutes;
    float temperature;
    float humidity;

    uint16_t aqi;

    bool particulate_available;
    bool environment_available;
    bool aqi_available;

} aqi_data_t;

/* Store the latest AQI data for other components. */
void aqi_data_publish(const aqi_data_t *data);

/* Retrieve the latest AQI data. Returns false if none is available. */
bool aqi_data_get_latest(aqi_data_t *data);

#endif
