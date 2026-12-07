idf_component_register(
    SRCS "aqi_espnow.c"
    INCLUDE_DIRS "include"
    REQUIRES
        aqi_data
        esp_wifi
        esp_event
        esp_common
        log
)