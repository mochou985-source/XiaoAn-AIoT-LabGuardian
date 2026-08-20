idf_component_register(
    SRCS "vision_manager.c"
    INCLUDE_DIRS "include"
    REQUIRES
        freertos
        log
        esp_timer
        esp_common
        driver
        heap
        project_config
        llm_client
        ui_manager
        esp_driver_cam
        esp_cam_sensor
        esp_video
        esp_driver_jpeg
        nvs_flash
)