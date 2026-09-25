idf_component_register(
    SRCS "wake_reply.c"
    INCLUDE_DIRS "include"
    REQUIRES audio_manager freertos
    EMBED_FILES "assets/wake_reply.pcm"
)
