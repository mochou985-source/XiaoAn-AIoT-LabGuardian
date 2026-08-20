idf_component_register(
    SRCS "comm_manager.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_wifi
        esp_event
        esp_netif
        mqtt
        nvs_flash
        json
        log
        freertos
        sensor_manager
        project_config
)
