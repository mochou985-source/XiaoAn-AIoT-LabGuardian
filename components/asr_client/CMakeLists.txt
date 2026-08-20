idf_component_register(
    SRCS "asr_client.c"
    INCLUDE_DIRS "include"
    REQUIRES
        log
        freertos
        esp_http_client
        mbedtls
        esp_timer
        json
        project_config
)
