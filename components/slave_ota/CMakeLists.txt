idf_component_register(
    SRCS "slave_ota.c"
    INCLUDE_DIRS "include"
    REQUIRES log esp_partition app_update esp_event esp_netif esp_hosted driver
)
