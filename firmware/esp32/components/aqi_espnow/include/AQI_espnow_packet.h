#ifndef AQI_ESPNOW_PACKET_H
#define AQI_ESPNOW_PACKET_H

#include <stdint.h>

#define AQI_TIMESTAMP_LENGTH 26

#define AQI_FLAG_PARTICULATE_AVAILABLE  (1U << 0)
#define AQI_FLAG_ENVIRONMENT_AVAILABLE  (1U << 1)
#define AQI_FLAG_AQI_AVAILABLE          (1U << 2)

typedef struct {
    uint32_t sequence;
    char timestamp[AQI_TIMESTAMP_LENGTH];
    uint8_t reserved0[2];

    float pm25;
    float pm10;
    float temperature;
    float humidity;

    uint16_t aqi;
    uint8_t availability_flags;
    uint8_t reserved1[5];

} aqi_espnow_packet_t;

_Static_assert(sizeof(aqi_espnow_packet_t) == 56,
               "ESP-NOW packet size mismatch");

#endif