idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES
        sht20
        pms5003
        storage
        connectivity
        aqi
        aqi_data
        aqi_espnow
        aqi_mqtt
        littlefs
        freertos
        esp_common
        log
        esp_event
        esp_netif
        esp_wifi
        lwip
)