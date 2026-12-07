#ifndef AQI_ESPNOW_H
#define AQI_ESPNOW_H

#include "esp_err.h"
#include "aqi_data.h"

/**
 * Initialize ESP-NOW and register the display ESP32 as peer.
 */
esp_err_t aqi_espnow_init(void);

/**
 * Convert AQI data into an ESP-NOW packet and transmit it.
 */
esp_err_t aqi_espnow_send(const aqi_data_t *data);

#endif