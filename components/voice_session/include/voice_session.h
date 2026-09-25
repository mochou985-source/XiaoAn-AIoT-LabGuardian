#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "sensor_manager.h"

typedef enum {
    VOICE_SESSION_ASR = 0,
    VOICE_SESSION_THINKING,
    VOICE_SESSION_SPEAKING,
    VOICE_SESSION_DONE,
    VOICE_SESSION_CANCELLED,
    VOICE_SESSION_ERROR,
} voice_session_state_t;
typedef enum {
    VOICE_EVENT_STATE = 0,
    VOICE_EVENT_TRANSCRIPT,
    VOICE_EVENT_REPLY_DELTA,
    VOICE_EVENT_REPLY_FINAL,
} voice_session_event_kind_t;
typedef struct {
    uint32_t asr_ms;
    uint32_t first_token_ms;
    uint32_t first_sentence_ms;
    uint32_t first_pcm_ms; /* PCM queue admission, not measured speaker onset */
    uint32_t total_ms;
    uint32_t sentences;
} voice_session_metrics_t;
typedef struct {
    uint32_t turn_id;
    voice_session_event_kind_t kind;
    voice_session_state_t state;
    esp_err_t error;
    char text[1536]; /* owned by this event; no cJSON/HTTP buffer pointers */
    voice_session_metrics_t metrics;
} voice_session_event_t;

/* Callbacks are serialized and run on worker tasks. The event is valid only
 * for the call: copy if handing it to another task. Do not block on networking
 * or start another voice request from a callback. Use turn_id to reject any UI
 * message that belongs to an old turn. */
typedef void (*voice_session_cb_t)(const voice_session_event_t *event, void *user);
esp_err_t voice_session_init(voice_session_cb_t callback, void *user);

/* Copies input before returning. PCM must be 16kHz PCM16LE MONO, max 20s.
 * ASR uploads one completed recording; LLM and TTS responses are actual SSE.
 * One active turn; returns INVALID_STATE while cancelling/finishing another. */
esp_err_t voice_session_start_pcm(const uint8_t *pcm, size_t len,
                                const sensor_data_t *sensor, uint32_t *turn_id);
esp_err_t voice_session_start_text(const char *text, const sensor_data_t *sensor,
                                 uint32_t *turn_id);

/* Nonblocking, immediately requests playback stop and suppresses further text
 * and speaking callbacks. busy remains true until owner workers release their
 * network/audio resources, then one CANCELLED state event is delivered.
 * Half duplex: no acoustic echo cancellation / voice barge-in is claimed.
 * A touch button or a safety event may cancel while audio is playing. */
void voice_session_cancel(void);
bool voice_session_busy(void);

/* Speak a validated platform notice verbatim; never invoke the LLM. */
esp_err_t voice_session_announce(const char *text, uint32_t *turn_id);
