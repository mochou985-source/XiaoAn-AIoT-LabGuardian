idf_component_register(
    SRCS "synth6988.c" "utf8_gbk.c"
    INCLUDE_DIRS "include"
    REQUIRES driver log freertos esp_timer project_config
)
