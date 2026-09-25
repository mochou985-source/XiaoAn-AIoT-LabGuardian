#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
typedef struct audio_pcm_stream audio_pcm_stream_t;
esp_err_t audio_manager_pcm_stream_begin(uint32_t rate, audio_pcm_stream_t **stream);
esp_err_t audio_manager_pcm_stream_write(audio_pcm_stream_t *stream, const uint8_t *data, size_t length);
esp_err_t audio_manager_pcm_stream_end(audio_pcm_stream_t *stream);
esp_err_t audio_manager_stop_playback(void);
