set(srcs
    "face_mode.cpp"
)

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    REQUIRES who_cam who_frame_cap who_recognition human_face_recognition esp_video ui_manager vision_manager spiffs
)
