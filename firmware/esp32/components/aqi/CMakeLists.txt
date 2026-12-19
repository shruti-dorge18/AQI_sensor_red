idf_component_register(
    SRCS "aqi_calculation.c" "aqi_history.c"
    INCLUDE_DIRS "."
    REQUIRES esp_common
)
