idf_component_register(
    SRCS "actuator_manager.c"
    INCLUDE_DIRS "include"
    REQUIRES driver log freertos project_config uart_sensor
)
