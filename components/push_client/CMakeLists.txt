idf_component_register(
    SRCS "push_client.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_http_client
        esp-tls
        mbedtls
        log
        freertos
        project_config
)
