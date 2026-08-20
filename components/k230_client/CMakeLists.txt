idf_component_register(
    SRCS "k230_client.c"
    INCLUDE_DIRS "include"
    REQUIRES log freertos json usb usb_host_cdc_acm mbedtls esp_timer heap
)
