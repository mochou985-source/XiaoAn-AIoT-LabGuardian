idf_component_register(SRCS "voice_transport.c" "voice_sse.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_http_client esp-tls esp_timer freertos)
