idf_component_register(
    SRCS "audio_manager.c"
    INCLUDE_DIRS "include"
    REQUIRES
        driver
        log
        freertos
        project_config
        esp_timer
        esp_codec_dev
        esp-sr
)
