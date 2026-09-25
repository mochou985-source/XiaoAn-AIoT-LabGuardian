idf_component_register(
    SRCS "uart_sensor.c"
    INCLUDE_DIRS "include"
    REQUIRES
        driver
        freertos
        log
        esp_timer
        json
        sensor_manager
)
