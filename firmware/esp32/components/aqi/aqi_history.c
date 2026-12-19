#include "aqi_history.h"

#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

#define AQI_HISTORY_VALIDITY_BYTES \
    ((AQI_HISTORY_WINDOW_MINUTES + 7U) / 8U)
#define AQI_HISTORY_RECORD_SIZE 12U
#define AQI_HISTORY_FILE "/littlefs/pm_history.bin"
#define AQI_HISTORY_WINDOW_SECONDS (AQI_HISTORY_WINDOW_MINUTES * 60U)

/* 16-bit PM values and an epoch timestamp: about 17 KiB on LittleFS. */
static uint16_t pm25_history[AQI_HISTORY_WINDOW_MINUTES];
static uint16_t pm10_history[AQI_HISTORY_WINDOW_MINUTES];
static uint32_t timestamp_history[AQI_HISTORY_WINDOW_MINUTES];
static uint8_t validity[AQI_HISTORY_VALIDITY_BYTES];
static bool initialized;

static uint32_t crc32(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

static uint16_t read_u16(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t read_u32(const uint8_t *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static void write_u16(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
}

static void write_u32(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
    data[2] = (uint8_t)(value >> 16);
    data[3] = (uint8_t)(value >> 24);
}

static bool slot_is_valid(size_t index)
{
    return (validity[index / 8U] & (uint8_t)(1U << (index % 8U))) != 0;
}

static void set_slot_valid(size_t index, bool valid)
{
    uint8_t mask = (uint8_t)(1U << (index % 8U));
    if (valid) {
        validity[index / 8U] |= mask;
    } else {
        validity[index / 8U] &= (uint8_t)~mask;
    }
}

static bool persist_slot(
    uint16_t index,
    uint32_t timestamp_epoch,
    uint16_t pm25,
    uint16_t pm10,
    bool valid)
{
    uint8_t record[AQI_HISTORY_RECORD_SIZE] = {0};
    if (valid) {
        write_u32(record, timestamp_epoch);
        write_u16(record + 4, pm25);
        write_u16(record + 6, pm10);
        write_u32(record + 8, crc32(record, 8));
    }

    FILE *file = fopen(AQI_HISTORY_FILE, "r+b");
    if (file == NULL) {
        return false;
    }

    bool ok = fseek(file, (long)index * AQI_HISTORY_RECORD_SIZE, SEEK_SET) == 0 &&
              fwrite(record, 1, sizeof(record), file) == sizeof(record) &&
              fflush(file) == 0 && fsync(fileno(file)) == 0;
    if (fclose(file) != 0) {
        ok = false;
    }
    return ok;
}

static esp_err_t create_history_file(void)
{
    FILE *file = fopen(AQI_HISTORY_FILE, "wb");
    if (file == NULL) {
        return ESP_FAIL;
    }

    uint8_t empty[AQI_HISTORY_RECORD_SIZE] = {0};
    for (size_t i = 0; i < AQI_HISTORY_WINDOW_MINUTES; i++) {
        if (fwrite(empty, 1, sizeof(empty), file) != sizeof(empty)) {
            fclose(file);
            return ESP_FAIL;
        }
    }

    bool ok = fflush(file) == 0 && fsync(fileno(file)) == 0;
    if (fclose(file) != 0) {
        ok = false;
    }
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t aqi_history_init(uint32_t now_epoch)
{
    memset(pm25_history, 0, sizeof(pm25_history));
    memset(pm10_history, 0, sizeof(pm10_history));
    memset(timestamp_history, 0, sizeof(timestamp_history));
    memset(validity, 0, sizeof(validity));
    initialized = false;

    FILE *file = fopen(AQI_HISTORY_FILE, "rb");
    if (file == NULL) {
        esp_err_t err = create_history_file();
        if (err != ESP_OK) {
            return err;
        }
        file = fopen(AQI_HISTORY_FILE, "rb");
        if (file == NULL) {
            return ESP_FAIL;
        }
    }

    uint32_t cutoff = (now_epoch > AQI_HISTORY_WINDOW_SECONDS)
                          ? now_epoch - AQI_HISTORY_WINDOW_SECONDS
                          : 0;
    uint8_t record[AQI_HISTORY_RECORD_SIZE];

    for (uint16_t i = 0; i < AQI_HISTORY_WINDOW_MINUTES; i++) {
        if (fread(record, 1, sizeof(record), file) != sizeof(record)) {
            fclose(file);
            esp_err_t reset_err = create_history_file();
            if (reset_err != ESP_OK) {
                return reset_err;
            }
            memset(pm25_history, 0, sizeof(pm25_history));
            memset(pm10_history, 0, sizeof(pm10_history));
            memset(timestamp_history, 0, sizeof(timestamp_history));
            memset(validity, 0, sizeof(validity));
            initialized = true;
            return ESP_OK;
        }

        uint32_t timestamp = read_u32(record);
        if (timestamp == 0 || read_u32(record + 8) != crc32(record, 8)) {
            continue;
        }

        /* Slots are keyed by epoch-minute modulo the rolling-window size. */
        if (((timestamp / 60U) % AQI_HISTORY_WINDOW_MINUTES) != i) {
            continue;
        }

        if (timestamp >= cutoff && timestamp <= now_epoch) {
            timestamp_history[i] = timestamp;
            pm25_history[i] = read_u16(record + 4);
            pm10_history[i] = read_u16(record + 6);
            set_slot_valid(i, true);
        }
    }

    fclose(file);
    initialized = true;
    return ESP_OK;
}

esp_err_t aqi_history_add(
    uint32_t timestamp_epoch,
    uint16_t pm25,
    uint16_t pm10,
    bool valid)
{
    if (!initialized || timestamp_epoch == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    uint16_t index = (uint16_t)((timestamp_epoch / 60U) %
                                AQI_HISTORY_WINDOW_MINUTES);
    timestamp_history[index] = valid ? timestamp_epoch : 0;
    set_slot_valid(index, valid);
    if (valid) {
        pm25_history[index] = pm25;
        pm10_history[index] = pm10;
    } else {
        pm25_history[index] = 0;
        pm10_history[index] = 0;
    }

    return persist_slot(index, timestamp_epoch, pm25, pm10, valid)
               ? ESP_OK
               : ESP_FAIL;
}

esp_err_t aqi_history_get_average(
    uint32_t now_epoch,
    aqi_history_average_t *average)
{
    if (average == NULL || !initialized || now_epoch == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t pm25_sum = 0;
    uint32_t pm10_sum = 0;
    uint16_t valid_minutes = 0;
    uint32_t cutoff = (now_epoch > AQI_HISTORY_WINDOW_SECONDS)
                          ? now_epoch - AQI_HISTORY_WINDOW_SECONDS
                          : 0;

    for (size_t i = 0; i < AQI_HISTORY_WINDOW_MINUTES; i++) {
        if (slot_is_valid(i) && timestamp_history[i] >= cutoff &&
            timestamp_history[i] <= now_epoch) {
            pm25_sum += pm25_history[i];
            pm10_sum += pm10_history[i];
            valid_minutes++;
        }
    }

    average->valid_minutes = valid_minutes;
    if (valid_minutes == 0) {
        average->pm25_average = 0.0f;
        average->pm10_average = 0.0f;
        return ESP_ERR_NOT_FOUND;
    }

    average->pm25_average = (float)pm25_sum / valid_minutes;
    average->pm10_average = (float)pm10_sum / valid_minutes;
    return ESP_OK;
}
