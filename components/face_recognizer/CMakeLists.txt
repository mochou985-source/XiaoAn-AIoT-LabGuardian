idf_component_register(
    SRCS "face_recognizer.cpp"
    INCLUDE_DIRS "include"
    REQUIRES
        nvs_flash
        esp_timer
        freertos
        log
        spiffs
        k230_client
        ui_manager
        who_cam
        who_detect
        who_recognition
        who_frame_cap
        who_task
        human_face_detect
        human_face_recognition
        esp-dl
)
