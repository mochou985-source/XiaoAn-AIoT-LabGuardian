#pragma once

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "voice_transport.h"

typedef void (*mimo_tts_cb_t)(esp_err_t err, const uint8_t *pcm_data, size_t len);

esp_err_t mimo_tts_init(void);
esp_err_t mimo_tts_speak(const char *text, uint8_t **pcm_out, size_t *len_out);
esp_err_t mimo_tts_speak_async(const char *text, mimo_tts_cb_t cb);
bool mimo_tts_is_ready(void);

/* Frozen once per request; updates affect the next request only.
 * Defaults to the original Chinese female voice 冰糖. Style is an optional
 * natural-language performance instruction, never spoken text. */
typedef struct {
    char voice[33];
    char style[384];
} mimo_tts_voice_config_t;
esp_err_t mimo_tts_set_voice(const char *voice, const char *style);
esp_err_t mimo_tts_get_voice(mimo_tts_voice_config_t *out);

/* Callback PCM is borrowed until callback returns. Returning an error aborts.
 * MiMo v2.5 TTS emits PCM16LE mono at 24000 Hz, not 16000 Hz. */
typedef esp_err_t (*mimo_tts_pcm_cb_t)(const uint8_t *pcm, size_t len,
                                     uint32_t sample_rate, void *user);
esp_err_t mimo_tts_stream(const char *text, mimo_tts_pcm_cb_t callback,
                         voice_cancel_fn_t cancelled, void *user);
