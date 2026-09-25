idf_component_register(SRCS "voice_session.c" "voice_sentence.c"
    INCLUDE_DIRS "include"
    REQUIRES audio_manager mimo_asr mimo_tts llm_client sensor_manager
             voice_transport esp_timer freertos)
