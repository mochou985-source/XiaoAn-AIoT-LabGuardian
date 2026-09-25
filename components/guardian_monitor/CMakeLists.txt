idf_component_register(
    SRCS "guardian_core.c" "guardian_monitor.c"
    INCLUDE_DIRS "include"
    REQUIRES uart_sensor freertos esp_timer esp_hw_support nvs_flash sensor_manager  vision_review json project_config
)
