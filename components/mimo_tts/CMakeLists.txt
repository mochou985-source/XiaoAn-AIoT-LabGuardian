idf_component_register(
    SRCS "mimo_tts.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_http_client esp-tls mbedtls json esp_timer freertos project_config voice_transport
)
