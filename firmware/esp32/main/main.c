#define AQI_LITTLEFS_PROVISIONING 0

#include <string.h>
#include "esp_log.h"
#include "esp_err.h"
#include "wifi_config.h"

#if AQI_LITTLEFS_PROVISIONING

#include "esp_littlefs.h"

#define STORAGE_PARTITION "storage"

static const char *TAG = "AQI_PROVISION";

void app_main(void)
{
    ESP_LOGW(TAG, "LITTLEFS PROVISIONING MODE");
    ESP_LOGW(TAG, "Formatting partition: %s", STORAGE_PARTITION);
    ESP_LOGW(TAG, "All existing data in this partition will be erased.");

    esp_err_t err = esp_littlefs_format(STORAGE_PARTITION);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "LittleFS formatting failed: %s",
                 esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "LittleFS formatting completed successfully.");
}

#else

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_sntp.h"

#include "sht20.h"
#include "pms5003.h"
#include "aqi_storage.h"
#include "aqi_calculation.h"
#include "aqi_history.h"
#include "aqi_data.h"
#include "aqi_espnow.h"
#include "aqi_mqtt.h"

static const char *TAG = "AQI";

static EventGroupHandle_t wifi_event_group;

static const int WIFI_CONNECTED_BIT = BIT0;

static bool ntp_started = false;
static volatile bool ntp_time_synced = false;

static bool pms_initialized = false;
static bool sht_initialized = false;
static bool espnow_initialized = false;

/* NTP synchronization callback. */
static void time_sync_notification_cb(struct timeval *tv)
{
    (void)tv;

    ntp_time_synced = true;

    ESP_LOGI(TAG, "System time synchronized with NTP");
}

/* Verify system time. */
static bool is_time_valid(void)
{
    time_t now = time(NULL);

    return ntp_time_synced && now > 1704067200;
}

/*
 * Generate ISO 8601 timestamp in Indian Standard Time.
 *
 * Example:
 * 2026-11-11T01:10:00+05:30
 */
static bool generate_timestamp(char *timestamp, size_t size)
{
    if (timestamp == NULL || size < 26)
    {
        return false;
    }

    time_t now = time(NULL);
    struct tm local_time;

    if (localtime_r(&now, &local_time) == NULL)
    {
        return false;
    }

    char date_time[20];

    if (strftime(date_time, sizeof(date_time),
                 "%Y-%m-%dT%H:%M:%S",
                 &local_time) == 0)
    {
        return false;
    }

    int written = snprintf(timestamp, size,
                           "%s+05:30", date_time);

    return written == 25;
}

/* Wi-Fi event handler with temporary network scan diagnostics. */
static void wifi_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{
    (void)arg;

    if (event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_START)
    {

        ESP_LOGI(TAG, "Wi-Fi started. Scanning nearby networks...");

        wifi_scan_config_t scan_config = {
            .ssid = NULL,
            .bssid = NULL,
            .channel = 0,
            .show_hidden = true,
            .scan_type = WIFI_SCAN_TYPE_ACTIVE};

        esp_err_t err = esp_wifi_scan_start(&scan_config, false);

        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "Wi-Fi scan failed: %s",
                     esp_err_to_name(err));
            esp_wifi_connect();
        }
    }
    else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_SCAN_DONE)
    {

        uint16_t ap_count = 0;

        esp_err_t err = esp_wifi_scan_get_ap_num(&ap_count);

        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "Could not get AP count");
            esp_wifi_connect();
            return;
        }

        ESP_LOGI(TAG, "========== WIFI SCAN ==========");
        ESP_LOGI(TAG, "Networks detected: %u", ap_count);

        uint16_t records_to_read =
            (ap_count > 30) ? 30 : ap_count;

        wifi_ap_record_t *records = NULL;

        if (records_to_read > 0)
        {
            records = calloc(records_to_read, sizeof(wifi_ap_record_t));
        }

        bool target_found = false;

        if (records != NULL)
        {

            err = esp_wifi_scan_get_ap_records(
                &records_to_read,
                records);

            if (err == ESP_OK)
            {

                for (uint16_t i = 0; i < records_to_read; i++)
                {

                    ESP_LOGI(TAG,
                             "SSID: %s | RSSI: %d | Channel: %d | Security: %d",
                             (char *)records[i].ssid,
                             records[i].rssi,
                             records[i].primary,
                             records[i].authmode);

                    if (strcmp((char *)records[i].ssid,
                               WIFI_SSID) == 0)
                    {

                        target_found = true;

                        ESP_LOGI(TAG,
                                 "TARGET WIFI FOUND: %s",
                                 WIFI_SSID);
                    }
                }
            }
            else
            {
                ESP_LOGE(TAG, "Could not retrieve scan records: %s",
                         esp_err_to_name(err));
            }

            free(records);
        }
        else if (records_to_read > 0)
        {

            ESP_LOGE(TAG, "Memory allocation failed for Wi-Fi scan");
        }

        if (!target_found)
        {
            ESP_LOGE(TAG,
                     "TARGET WIFI NOT FOUND: %s",
                     WIFI_SSID);
        }

        ESP_LOGI(TAG, "===============================");

        ESP_LOGI(TAG, "Attempting Wi-Fi connection...");
        esp_wifi_connect();
    }
    else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_STA_DISCONNECTED)
    {

        wifi_event_sta_disconnected_t *event =
            (wifi_event_sta_disconnected_t *)event_data;

        xEventGroupClearBits(
            wifi_event_group,
            WIFI_CONNECTED_BIT);

        ESP_LOGE(TAG,
                 "Wi-Fi disconnected! Reason code: %d",
                 event->reason);

        esp_wifi_connect();
    }
    else if (event_base == IP_EVENT &&
             event_id == IP_EVENT_STA_GOT_IP)
    {

        ip_event_got_ip_t *event =
            (ip_event_got_ip_t *)event_data;

        xEventGroupSetBits(
            wifi_event_group,
            WIFI_CONNECTED_BIT);

        ESP_LOGI(TAG, "Wi-Fi connected! IP: " IPSTR,
                 IP2STR(&event->ip_info.ip));

        if (!espnow_initialized)
        {

            esp_err_t espnow_err = aqi_espnow_init();

            if (espnow_err == ESP_OK)
            {
                espnow_initialized = true;
                ESP_LOGI(TAG, "ESP-NOW sender ready");

                /*
                 * The first sensor sample can finish while Wi-Fi is still
                 * connecting. Send that cached sample now instead of making
                 * the display wait for the next 60-second sampling cycle.
                 */
                aqi_data_t latest;
                if (aqi_data_get_latest(&latest))
                {
                    esp_err_t send_err = aqi_espnow_send(&latest);
                    if (send_err != ESP_OK)
                    {
                        ESP_LOGW(TAG,
                                 "Initial ESP-NOW data transmission failed: %s",
                                 esp_err_to_name(send_err));
                    }
                }
            }
            else
            {
                ESP_LOGE(TAG, "ESP-NOW initialization failed: %s",
                         esp_err_to_name(espnow_err));
            }
        }

        if (!ntp_started)
        {

            setenv("TZ", "IST-5:30", 1);
            tzset();

            esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
            esp_sntp_setservername(0, "pool.ntp.org");

            esp_sntp_set_time_sync_notification_cb(
                time_sync_notification_cb);

            esp_sntp_init();

            ntp_started = true;

            ESP_LOGI(TAG, "NTP synchronization started");
        }
    }
}

/* Initialize Wi-Fi. */
static esp_err_t wifi_init(void)
{
    wifi_event_group = xEventGroupCreate();

    if (wifi_event_group == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = esp_netif_init();

    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    {
        goto cleanup_event_group;
    }

    err = esp_event_loop_create_default();

    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    {
        goto cleanup_event_group;
    }

    esp_netif_t *sta_netif = esp_netif_create_default_wifi_sta();

    if (sta_netif == NULL)
    {
        err = ESP_FAIL;
        goto cleanup_event_group;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();

    err = esp_wifi_init(&cfg);

    if (err != ESP_OK)
    {
        goto cleanup_event_group;
    }

    err = esp_event_handler_register(
        WIFI_EVENT,
        ESP_EVENT_ANY_ID,
        wifi_event_handler,
        NULL);

    if (err != ESP_OK)
    {
        goto cleanup_wifi;
    }

    err = esp_event_handler_register(
        IP_EVENT,
        IP_EVENT_STA_GOT_IP,
        wifi_event_handler,
        NULL);

    if (err != ESP_OK)
    {
        goto cleanup_wifi_handlers;
    }

    wifi_config_t wifi_config = {0};

    snprintf(
        (char *)wifi_config.sta.ssid,
        sizeof(wifi_config.sta.ssid),
        "%s",
        WIFI_SSID);

    snprintf(
        (char *)wifi_config.sta.password,
        sizeof(wifi_config.sta.password),
        "%s",
        WIFI_PASSWORD);

    /* Keep the station scan and ESP-NOW peer on the requested channel. */
    wifi_config.sta.channel = 6;

    err = esp_wifi_set_mode(WIFI_MODE_STA);

    if (err != ESP_OK)
    {
        goto cleanup_all_handlers;
    }

    err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);

    if (err != ESP_OK)
    {
        goto cleanup_all_handlers;
    }

    err = esp_wifi_start();

    if (err != ESP_OK)
    {
        goto cleanup_all_handlers;
    }

    ESP_LOGI(TAG, "Wi-Fi station started");

    return ESP_OK;

cleanup_all_handlers:

    esp_event_handler_unregister(
        IP_EVENT,
        IP_EVENT_STA_GOT_IP,
        wifi_event_handler);

cleanup_wifi_handlers:

    esp_event_handler_unregister(
        WIFI_EVENT,
        ESP_EVENT_ANY_ID,
        wifi_event_handler);

cleanup_wifi:

    esp_wifi_deinit();

cleanup_event_group:

    vEventGroupDelete(wifi_event_group);
    wifi_event_group = NULL;

    return err;
}

/* Publish latest data in logs. */
static void log_aqi_data(const aqi_data_t *data)
{
    ESP_LOGI(TAG, "========== AQI DATA ==========");

    ESP_LOGI(TAG, "Timestamp: %s", data->timestamp);

    ESP_LOGI(TAG, "Particulate available: %s",
             data->particulate_available ? "YES" : "NO");

    if (data->particulate_available)
    {
        ESP_LOGI(TAG,
                 "PM2.5: %.2f ug/m3 | PM10: %.2f ug/m3",
                 (double)data->pm25,
                 (double)data->pm10);
        ESP_LOGI(TAG, "Trailing 24h PM averages: PM2.5=%.2f PM10=%.2f ug/m3 (%u valid minutes)",
                 (double)data->pm25_average,
                 (double)data->pm10_average,
                 (unsigned)data->valid_minutes);
    }

    ESP_LOGI(TAG, "Environment available: %s",
             data->environment_available ? "YES" : "NO");

    if (data->environment_available)
    {
        ESP_LOGI(TAG,
                 "Temperature: %.2f C | Humidity: %.2f%%",
                 (double)data->temperature,
                 (double)data->humidity);
    }

    ESP_LOGI(TAG, "AQI available: %s",
             data->aqi_available ? "YES" : "NO");

    if (data->aqi_available)
    {
        ESP_LOGI(TAG, "Current AQI: %u",
                 (unsigned)data->aqi);
    }

    ESP_LOGI(TAG, "==============================");
}

/* Main application. */
void app_main(void)
{
    esp_err_t err = aqi_storage_init();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Storage initialization failed: %s",
                 esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "Storage initialized");

    err = wifi_init();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Wi-Fi initialization failed: %s",
                 esp_err_to_name(err));
    }
    else
    {
        ESP_LOGI(TAG, "Wi-Fi initialized successfully");
    }

    /* Start MQTT. */
    err = aqi_mqtt_start();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "MQTT startup failed: %s",
                 esp_err_to_name(err));
    }

    /* Initialize PMS5003. */
    err = pms5003_init();

    if (err == ESP_OK)
    {
        pms_initialized = true;
        ESP_LOGI(TAG, "PMS5003 initialized");
    }
    else
    {
        ESP_LOGE(TAG, "PMS5003 initialization failed: %s",
                 esp_err_to_name(err));
    }

    /* Initialize SHT20. */
    err = sht20_init();

    if (err == ESP_OK)
    {
        sht_initialized = true;
        ESP_LOGI(TAG, "SHT20 initialized");
    }
    else
    {
        ESP_LOGE(TAG, "SHT20 initialization failed: %s",
                 esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "Operation AQI firmware started");

    TickType_t last_wake_time = xTaskGetTickCount();
    bool aqi_history_initialized = false;

    while (1)
    {

        float temperature = 0.0f;
        float humidity = 0.0f;

        uint16_t pm25 = 0;
        uint16_t pm10 = 0;

        esp_err_t pms_err = ESP_FAIL;
        esp_err_t sht_err = ESP_FAIL;

        aqi_data_t output = {0};

        /* Retry PMS5003 initialization if required. */
        if (!pms_initialized)
        {

            pms_err = pms5003_init();

            if (pms_err == ESP_OK)
            {
                pms_initialized = true;
                ESP_LOGI(TAG, "PMS5003 initialized successfully");
            }
        }

        /* Read PMS5003. */
        if (pms_initialized)
        {
            pms_err = pms5003_read(&pm25, &pm10);
        }

        /* Retry SHT20 initialization if required. */
        if (!sht_initialized)
        {

            sht_err = sht20_init();

            if (sht_err == ESP_OK)
            {
                sht_initialized = true;
                ESP_LOGI(TAG, "SHT20 initialized successfully");
            }
        }

        /* Read SHT20. */
        if (sht_initialized)
        {
            sht_err = sht20_read(&temperature, &humidity);
        }

        /* Load persistent history once wall-clock time is synchronized. */
        time_t current_time = time(NULL);
        if (!aqi_history_initialized && is_time_valid()) {
            esp_err_t init_err = aqi_history_init((uint32_t)current_time);
            if (init_err == ESP_OK) {
                aqi_history_initialized = true;
                ESP_LOGI(TAG, "Persistent PM history loaded");
            } else {
                ESP_LOGE(TAG, "PM history load failed: %s",
                         esp_err_to_name(init_err));
            }
        }

        /* Persist each valid PM sample in its independent 24-hour ring. */
        if (aqi_history_initialized) {
            esp_err_t history_err = aqi_history_add(
                (uint32_t)current_time,
                pm25,
                pm10,
                pms_err == ESP_OK);

            if (history_err != ESP_OK) {
                ESP_LOGE(TAG, "PM history update failed: %s",
                         esp_err_to_name(history_err));
            }
        }
        /* Populate particulate readings. */
        if (pms_err == ESP_OK)
        {

            output.pm25 = (float)pm25;
            output.pm10 = (float)pm10;
            output.particulate_available = true;
        }
        else
        {

            ESP_LOGW(TAG, "PMS5003 reading failed: %s",
                     esp_err_to_name(pms_err));
        }

        /* Populate environmental readings. */
        if (sht_err == ESP_OK)
        {

            output.temperature = temperature;
            output.humidity = humidity;
            output.environment_available = true;
        }
        else
        {

            ESP_LOGW(TAG, "SHT20 reading failed: %s",
                     esp_err_to_name(sht_err));
        }

        /* CPCB PM sub-indices use trailing 24-hour averages and require
         * at least 16 hours of data (960 one-minute samples).
         */
        aqi_history_average_t pm_average = {0};
        if (aqi_history_initialized &&
            aqi_history_get_average((uint32_t)current_time, &pm_average) == ESP_OK) {
            output.pm25_average = pm_average.pm25_average;
            output.pm10_average = pm_average.pm10_average;
            output.valid_minutes = pm_average.valid_minutes;
        }

        if (pm_average.valid_minutes >= AQI_HISTORY_MIN_VALID_MINUTES)
        {

            uint16_t current_aqi = 0;

            esp_err_t aqi_err = aqi_calculate(
                output.pm25_average,
                output.pm10_average,
                &current_aqi);

            if (aqi_err == ESP_OK)
            {

                output.aqi = current_aqi;
                output.aqi_available = true;
            }
            else
            {

                ESP_LOGE(TAG, "AQI calculation failed: %s",
                         esp_err_to_name(aqi_err));
            }
        }

        /* Generate timestamp and save complete readings. */
        if (is_time_valid())
        {

            if (!generate_timestamp(
                    output.timestamp,
                    sizeof(output.timestamp)))
            {

                ESP_LOGE(TAG, "Timestamp generation failed");
            }
            else if (pms_err == ESP_OK &&
                     sht_err == ESP_OK &&
                     output.aqi_available)
            {

                aqi_reading_t reading = {0};

                snprintf(
                    reading.timestamp,
                    sizeof(reading.timestamp),
                    "%s",
                    output.timestamp);

                reading.pm25 = pm25;
                reading.pm10 = pm10;
                reading.aqi = output.aqi;
                reading.temperature = temperature;
                reading.humidity = humidity;

                esp_err_t save_err = aqi_storage_save(&reading);

                if (save_err != ESP_OK)
                {

                    ESP_LOGE(TAG, "Upload queue save failed: %s",
                             esp_err_to_name(save_err));
                }
                else
                {

                    ESP_LOGI(TAG, "Reading saved to upload queue");
                }
            }
        }
        else
        {

            ESP_LOGW(TAG,
                     "NTP not synchronized; timestamped storage skipped");
        }

        /* Publish latest data for other components. */
        aqi_data_publish(&output);

        /* Send latest readings to the red display ESP32. */
        if (espnow_initialized)
        {
            esp_err_t send_err = aqi_espnow_send(&output);

            if (send_err != ESP_OK)
            {
                ESP_LOGW(TAG, "ESP-NOW data transmission failed");
            }
        }

        log_aqi_data(&output);

        /* One sampling cycle every 60 seconds. */
        vTaskDelayUntil(
            &last_wake_time,
            pdMS_TO_TICKS(60000));
    }
}

#endif
