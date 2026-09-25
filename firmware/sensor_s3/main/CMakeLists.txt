idf_component_register(
    SRCS "sensor_main.c" "sensor_protocol.c"
    INCLUDE_DIRS "."
    REQUIRES
        driver
        freertos
        log
        esp_rom
        esp_hw_support
        esp_timer
)
