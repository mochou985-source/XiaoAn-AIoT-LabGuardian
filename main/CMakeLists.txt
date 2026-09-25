idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        esp_event
        esp_timer
        esp_wifi
        esp_hosted
        esp_netif
        freertos
        log
        project_config
        ui_manager
        audio_manager
        voice_session
        wake_reply
        guardian_monitor
        vision_review
        uart_sensor
        cam_web
        llm_client
        face_recognizer
        esp_new_jpeg
        json
        slave_ota
)
