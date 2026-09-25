#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>
#include "voice_transport.h"

typedef void (*mimo_asr_cb_t)(esp_err_t err, const char *text);

esp_err_t mimo_asr_init(void);
/* Completed 16kHz PCM16LE mono recording; NOT realtime audio upload.
 * Output is assembled from SSE transcription chunks, then returned atomically. */
esp_err_t mimo_asr_recognize(const uint8_t *pcm, size_t pcm_len,
                            char *text, size_t capacity,
                            voice_cancel_fn_t cancelled, void *user);
esp_err_t mimo_asr_recognize_async(const uint8_t *pcm_data, size_t pcm_len,
                                    mimo_asr_cb_t cb);
