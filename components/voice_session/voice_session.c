#include "voice_session.h"
#include "voice_sentence.h"
#include "audio_manager.h"
#include "mimo_asr.h"
#include "mimo_tts.h"
#include "llm_client.h"
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"

typedef struct { bool eof; char text[241]; } sentence_message_t;
typedef struct {
    uint32_t id;
    int64_t started_us;
    uint8_t *pcm;
    size_t pcm_len;
    char input[1536], reply[1536];
    sensor_data_t sensor;
    bool has_sensor;
    bool plain_started;
    bool announcement;
    volatile bool cancelled, abort;
    volatile esp_err_t speech_error;
    volatile voice_session_state_t state;
    voice_session_metrics_t metrics;
    voice_sentence_t sentence;
    QueueHandle_t sentences;
    SemaphoreHandle_t speech_done;
    audio_pcm_stream_t *audio; /* only speech_task owns this handle */
} turn_t;

static const char *TAG = "VoiceSession";
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static turn_t *s_active;
static uint32_t s_next_id;
static voice_session_cb_t s_callback;
static void *s_callback_user;
static SemaphoreHandle_t s_event_mutex;

static uint32_t elapsed(turn_t *turn)
{
    return (uint32_t)((esp_timer_get_time() - turn->started_us) / 1000);
}
static bool cancelled(void *arg)
{
    turn_t *turn = arg;
    return turn->cancelled || turn->abort || turn->speech_error != ESP_OK;
}

static void emit(turn_t *turn, voice_session_event_kind_t kind,
                 voice_session_state_t state, esp_err_t error,
                 const char *text, bool terminal)
{
    if (!terminal && cancelled(turn)) return;
    if (!s_callback || xSemaphoreTake(s_event_mutex, pdMS_TO_TICKS(500)) != pdTRUE) return;
    if (!terminal && cancelled(turn)) { xSemaphoreGive(s_event_mutex); return; }
    voice_session_event_t event = {
        .turn_id = turn->id, .kind = kind, .state = state, .error = error,
        .metrics = turn->metrics,
    };
    if (text) {
        size_t len = strlen(text);
        if (len >= sizeof(event.text)) len = sizeof(event.text) - 1;
        /* Strings received from cJSON are complete UTF-8; at most 1535 bytes
         * are accepted by the transcript/reply assemblers before this call. */
        memcpy(event.text, text, len); event.text[len] = 0;
    }
    s_callback(&event, s_callback_user);
    xSemaphoreGive(s_event_mutex);
}

static esp_err_t on_pcm(const uint8_t *pcm, size_t len, uint32_t rate, void *arg)
{
    turn_t *turn = arg;
    if (cancelled(turn)) return ESP_ERR_INVALID_STATE;
    if (!turn->audio) {
        esp_err_t ret = audio_manager_pcm_stream_begin(rate, &turn->audio);
        if (ret != ESP_OK) return ret;
        if (cancelled(turn)) { audio_manager_stop_playback(); return ESP_ERR_INVALID_STATE; }
    }
    esp_err_t ret = audio_manager_pcm_stream_write(turn->audio, pcm, len);
    if (ret == ESP_OK && turn->metrics.first_pcm_ms == 0) {
        turn->metrics.first_pcm_ms = elapsed(turn);
        turn->state = VOICE_SESSION_SPEAKING;
        emit(turn, VOICE_EVENT_STATE, VOICE_SESSION_SPEAKING, ESP_OK, NULL, false);
    }
    return ret;
}

static void speech_task(void *arg)
{
    turn_t *turn = arg;
    sentence_message_t sentence;
    while (!cancelled(turn)) {
        if (xQueueReceive(turn->sentences, &sentence, pdMS_TO_TICKS(50)) != pdTRUE) continue;
        if (sentence.eof) break;
        esp_err_t ret = mimo_tts_stream(sentence.text, on_pcm, cancelled, turn);
        if (ret != ESP_OK) { turn->speech_error = ret; break; }
    }
    if (turn->audio) {
        if (cancelled(turn)) audio_manager_stop_playback();
        esp_err_t ret = audio_manager_pcm_stream_end(turn->audio);
        turn->audio = NULL;
        if (ret != ESP_OK && turn->speech_error == ESP_OK) turn->speech_error = ret;
    }
    xSemaphoreGive(turn->speech_done);
    vTaskDeleteWithCaps(NULL);
}

static int queue_sentence(const char *text, void *arg)
{
    turn_t *turn = arg;
    if (cancelled(turn)) return -1;
    sentence_message_t message = {0};
    memcpy(message.text, text, strlen(text) + 1);
    int64_t waiting = esp_timer_get_time();
    while (xQueueSend(turn->sentences, &message, pdMS_TO_TICKS(50)) != pdTRUE) {
        if (cancelled(turn)) return -1;
        if (esp_timer_get_time() - waiting > 15000000LL) {
            turn->speech_error = ESP_ERR_TIMEOUT;
            return -1;
        }
    }
    turn->metrics.sentences++;
    if (!turn->metrics.first_sentence_ms) turn->metrics.first_sentence_ms = elapsed(turn);
    return 0;
}

static esp_err_t on_text_delta(const char *text, void *arg)
{
    turn_t *turn = arg;
    if (cancelled(turn)) return ESP_ERR_INVALID_STATE;
    if (!turn->plain_started) {
        const char *start = text;
        while (*start == ' ' || *start == '\n' || *start == '\r' || *start == '\t') ++start;
        if (!*start) return ESP_OK;
        /* Reject unexpected JSON, code fences or markup before any TTS can
         * pronounce field names. The streaming prompt requests plain speech. */
        if (*start == '{' || *start == '[' || *start == '`' || *start == '<')
            return ESP_ERR_INVALID_RESPONSE;
        turn->plain_started = true;
    }
    if (!turn->metrics.first_token_ms) turn->metrics.first_token_ms = elapsed(turn);
    emit(turn, VOICE_EVENT_REPLY_DELTA, turn->state, ESP_OK, text, false);
    return voice_sentence_push(&turn->sentence, text, queue_sentence, turn) == 0 ?
        ESP_OK : ESP_ERR_INVALID_STATE;
}

static void turn_task(void *arg)
{
    turn_t *turn = arg;
    esp_err_t ret = ESP_OK;
    bool speech_started = false;
    if (turn->pcm) {
        turn->state = VOICE_SESSION_ASR;
        emit(turn, VOICE_EVENT_STATE, turn->state, ESP_OK, NULL, false);
        ret = mimo_asr_recognize(turn->pcm, turn->pcm_len, turn->input,
                                sizeof(turn->input), cancelled, turn);
        turn->metrics.asr_ms = elapsed(turn);
        free(turn->pcm); turn->pcm = NULL;
        if (ret != ESP_OK || cancelled(turn)) goto finish;
    }
    if (!turn->announcement) emit(turn, VOICE_EVENT_TRANSCRIPT, turn->state, ESP_OK, turn->input, false);
    turn->state = VOICE_SESSION_THINKING;
    emit(turn, VOICE_EVENT_STATE, turn->state, ESP_OK, NULL, false);
    if (xTaskCreateWithCaps(speech_task, "voice_tts", 16384, turn, 4, NULL,
                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ret = ESP_ERR_NO_MEM; goto finish;
    }
    speech_started = true;
    if (turn->announcement) {
        strlcpy(turn->reply, turn->input, sizeof(turn->reply));
        ret = on_text_delta(turn->input, turn);
    } else {
        ret = llm_client_voice_stream(turn->input, turn->has_sensor ? &turn->sensor : NULL,
                on_text_delta, cancelled, turn, turn->reply, sizeof(turn->reply));
    }
    if (ret == ESP_OK && !cancelled(turn)) {
        if (voice_sentence_finish(&turn->sentence, queue_sentence, turn)) ret = ESP_FAIL;
        else {
            emit(turn, VOICE_EVENT_REPLY_FINAL, turn->state, ESP_OK, turn->reply, false);
            sentence_message_t eof = {.eof = true};
            while (xQueueSend(turn->sentences, &eof, pdMS_TO_TICKS(50)) != pdTRUE) {
                if (cancelled(turn)) break;
            }
        }
    }
finish:
    if (ret != ESP_OK || turn->cancelled) {
        turn->abort = true;
        audio_manager_stop_playback();
    }
    if (speech_started) xSemaphoreTake(turn->speech_done, portMAX_DELAY);
    if (ret == ESP_OK && turn->speech_error != ESP_OK) ret = turn->speech_error;
    turn->metrics.total_ms = elapsed(turn);
    voice_session_state_t terminal = turn->cancelled ? VOICE_SESSION_CANCELLED :
        ret == ESP_OK ? VOICE_SESSION_DONE : VOICE_SESSION_ERROR;
    ESP_LOGI(TAG,
        "turn=%lu state=%d err=%s asr_ms=%lu token_ms=%lu sentence_ms=%lu pcm_ms=%lu total_ms=%lu phrases=%lu",
        (unsigned long)turn->id, terminal, esp_err_to_name(ret),
        (unsigned long)turn->metrics.asr_ms, (unsigned long)turn->metrics.first_token_ms,
        (unsigned long)turn->metrics.first_sentence_ms, (unsigned long)turn->metrics.first_pcm_ms,
        (unsigned long)turn->metrics.total_ms, (unsigned long)turn->metrics.sentences);
    /* Worker/resource completion precedes the terminal event. The next user
     * action may now start a new turn; UI consumers still filter by turn_id. */
    portENTER_CRITICAL(&s_mux);
    if (s_active == turn) s_active = NULL;
    portEXIT_CRITICAL(&s_mux);
    emit(turn, VOICE_EVENT_STATE, terminal, ret, NULL, true);
    free(turn->pcm);
    vQueueDelete(turn->sentences);
    vSemaphoreDelete(turn->speech_done);
    free(turn);
    vTaskDeleteWithCaps(NULL);
}

esp_err_t voice_session_init(voice_session_cb_t callback, void *user)
{
    if (!callback) return ESP_ERR_INVALID_ARG;
    if (voice_session_busy()) return ESP_ERR_INVALID_STATE;
    if (!s_event_mutex) s_event_mutex = xSemaphoreCreateMutex();
    if (!s_event_mutex) return ESP_ERR_NO_MEM;
    s_callback = callback; s_callback_user = user;
    mimo_asr_init(); mimo_tts_init();
    return ESP_OK;
}

static esp_err_t start_turn(const uint8_t *pcm, size_t len, const char *text,
                            const sensor_data_t *sensor, uint32_t *id, bool announcement)
{
    if (!s_callback || !id) return ESP_ERR_INVALID_STATE;
    if (voice_session_busy() || audio_manager_is_recording()) return ESP_ERR_INVALID_STATE;
    turn_t *turn = heap_caps_calloc(1, sizeof(*turn), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!turn) return ESP_ERR_NO_MEM;
    if (pcm) {
        turn->pcm = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!turn->pcm) { free(turn); return ESP_ERR_NO_MEM; }
        memcpy(turn->pcm, pcm, len); turn->pcm_len = len;
    } else memcpy(turn->input, text, strlen(text) + 1);
    if (sensor) { turn->sensor = *sensor; turn->has_sensor = true; }
    turn->announcement = announcement;
    turn->sentences = xQueueCreate(4, sizeof(sentence_message_t));
    turn->speech_done = xSemaphoreCreateBinary();
    if (!turn->sentences || !turn->speech_done) goto no_memory;
    portENTER_CRITICAL(&s_mux);
    if (s_active) {
        portEXIT_CRITICAL(&s_mux);
        vQueueDelete(turn->sentences); vSemaphoreDelete(turn->speech_done);
        free(turn->pcm); free(turn); return ESP_ERR_INVALID_STATE;
    }
    if (++s_next_id == 0) ++s_next_id;
    turn->id = s_next_id; *id = turn->id;
    turn->started_us = esp_timer_get_time();
    s_active = turn;
    portEXIT_CRITICAL(&s_mux);
    audio_manager_set_wake_enabled(false);
    if (xTaskCreateWithCaps(turn_task, "voice_turn", 20480, turn, 4, NULL,
                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        portENTER_CRITICAL(&s_mux);
        if (s_active == turn) s_active = NULL;
        portEXIT_CRITICAL(&s_mux);
        goto no_memory;
    }
    return ESP_OK;
no_memory:
    if (turn->sentences) vQueueDelete(turn->sentences);
    if (turn->speech_done) vSemaphoreDelete(turn->speech_done);
    free(turn->pcm); free(turn);
    return ESP_ERR_NO_MEM;
}

esp_err_t voice_session_start_pcm(const uint8_t *pcm, size_t len,
                                const sensor_data_t *sensor, uint32_t *id)
{
    if (!pcm || len < 320 || len > 16000 * 2 * 20 || (len & 1)) return ESP_ERR_INVALID_ARG;
    return start_turn(pcm, len, NULL, sensor, id, false);
}
esp_err_t voice_session_start_text(const char *text, const sensor_data_t *sensor, uint32_t *id)
{
    if (!text || !text[0] || strlen(text) >= 1536) return ESP_ERR_INVALID_ARG;
    return start_turn(NULL, 0, text, sensor, id, false);
}
void voice_session_cancel(void)
{
    portENTER_CRITICAL(&s_mux);
    if (s_active) s_active->cancelled = true;
    portEXIT_CRITICAL(&s_mux);
    audio_manager_stop_playback();
}
bool voice_session_busy(void)
{
    portENTER_CRITICAL(&s_mux);
    bool busy = s_active != NULL;
    portEXIT_CRITICAL(&s_mux);
    return busy;
}

esp_err_t voice_session_announce(const char *text, uint32_t *id)
{
    if (!text || !text[0] || strlen(text) > 240) return ESP_ERR_INVALID_ARG;
    return start_turn(NULL, 0, text, NULL, id, true);
}
