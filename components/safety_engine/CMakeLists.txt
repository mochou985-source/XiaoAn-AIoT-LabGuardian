idf_component_register(
    SRCS "lab_logger.c" "scene_recognizer.c" "ds_fusion.c" "safety_engine.c" "adaptive_baseline.c"
    INCLUDE_DIRS "include"
    REQUIRES
        log
        freertos
        esp_timer
        driver
        sensor_manager
        uart_sensor
        nvs_flash
        storage_manager
        push_client
)
