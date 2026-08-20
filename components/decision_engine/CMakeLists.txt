idf_component_register(
    SRCS "decision_engine.c"
    INCLUDE_DIRS "include"
    REQUIRES
        freertos
        log
        sensor_manager
        actuator_manager
        project_config
)
