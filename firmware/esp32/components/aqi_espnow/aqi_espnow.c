#include <string.h>

#include "aqi_espnow.h"
#include "AQI_espnow_packet.h"

#include "esp_log.h"
#include "esp_now.h"
#include "esp_wifi.h"

static const char *TAG = "AQI_ESPNOW";

/* Display peer MAC; ESP-NOW runs on Wi-Fi channel 6. */
static const uint8_t peer_mac[6] = {
    0x7C, 0x87, 0xCE, 0x27, 0xFE, 0xEC
};
static const uint8_t espnow_channel = 6;

static uint32_t packet_sequence = 0;


/* ESP-NOW transmission callback. */
static void espnow_send_callback(
    const esp_now_send_info_t *tx_info,
    esp_now_send_status_t status)
{
    (void)tx_info;

    if (status == ESP_NOW_SEND_SUCCESS) {
        ESP_LOGI(TAG, "Packet delivered to MAC peer");
    } else {
        ESP_LOGW(TAG, "Packet transmission failed");
    }
}


/* Initialize ESP-NOW. Wi-Fi must already be started. */
esp_err_t aqi_espnow_init(void)
{
    uint8_t channel = 0;
    wifi_second_chan_t second_channel;
    esp_err_t err = esp_wifi_get_channel(&channel, &second_channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get Wi-Fi channel: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Using Wi-Fi channel: %u", channel);

    err = esp_now_init();

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ESP-NOW initialization failed: %s",
                 esp_err_to_name(err));
        return err;
    }

    err = esp_now_register_send_cb(espnow_send_callback);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Send callback registration failed: %s",
                 esp_err_to_name(err));
        esp_now_deinit();
        return err;
    }

    esp_now_peer_info_t peer = {0};

    memcpy(peer.peer_addr, peer_mac, sizeof(peer_mac));

    peer.channel = espnow_channel;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;

    err = esp_now_add_peer(&peer);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Adding display peer failed: %s",
                 esp_err_to_name(err));
        esp_now_deinit();
        return err;
    }

    ESP_LOGI(TAG, "ESP-NOW initialized successfully");
    ESP_LOGI(TAG, "Peer %02X:%02X:%02X:%02X:%02X:%02X registered",
             peer_mac[0], peer_mac[1], peer_mac[2],
             peer_mac[3], peer_mac[4], peer_mac[5]);

    return ESP_OK;
}


/* Convert sensor data into the shared ESP-NOW packet. */
esp_err_t aqi_espnow_send(const aqi_data_t *data)
{
    if (data == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    aqi_espnow_packet_t packet = {0};

    packet.sequence = ++packet_sequence;

    memcpy(
        packet.timestamp,
        data->timestamp,
        sizeof(packet.timestamp)
    );

    packet.pm25 = data->pm25;
    packet.pm10 = data->pm10;
    packet.temperature = data->temperature;
    packet.humidity = data->humidity;
    packet.aqi = data->aqi;

    if (data->particulate_available) {
        packet.availability_flags |=
            AQI_FLAG_PARTICULATE_AVAILABLE;
    }

    if (data->environment_available) {
        packet.availability_flags |=
            AQI_FLAG_ENVIRONMENT_AVAILABLE;
    }

    if (data->aqi_available) {
        packet.availability_flags |=
            AQI_FLAG_AQI_AVAILABLE;
    }

    esp_err_t err = esp_now_send(
        peer_mac,
        (const uint8_t *)&packet,
        sizeof(packet)
    );

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ESP-NOW send failed: %s",
                 esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "ESP-NOW packet queued: sequence %lu",
                 (unsigned long)packet.sequence);
    }

    return err;
}
