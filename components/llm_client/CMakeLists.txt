idf_component_register(
    SRCS "llm_client.c" "lab_experiment_kb.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_http_client
        esp-tls
        mbedtls
        json
        log
        freertos
        sensor_manager
        project_config
        storage_manager
        voice_transport
)
