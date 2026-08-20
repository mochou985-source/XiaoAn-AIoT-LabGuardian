idf_component_register(
    SRCS "uart_sensor.c"
    INCLUDE_DIRS "include"
    REQUIRES
        driver
        freertos
        log
        json
        sensor_manager
)
