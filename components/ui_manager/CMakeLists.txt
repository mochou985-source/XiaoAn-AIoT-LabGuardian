idf_component_register(
    SRCS "lv_font_chinese_16.c" "lv_font_chinese_20.c" "ui_manager.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_lcd
        freertos
        log
        esp_common
        sensor_manager
        project_config
        esp_lvgl_port
        esp_lcd_ek79007
        esp_lcd_touch_gt911
)
