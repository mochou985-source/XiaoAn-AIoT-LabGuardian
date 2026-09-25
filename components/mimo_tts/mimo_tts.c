/* MiMo's documented streaming PCM format is 24 kHz, signed 16-bit LE, mono.
 * https://mimo.mi.com/docs/en-US/quick-start/usage-guide/audio/speech-synthesis-v2.5
 * This is real SSE audio output, not an entire JSON response called streaming. */
#include "mimo_tts.h"
#include "voice_transport.h"
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "mbedtls/base64.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "project_config.h"

#define TTS_RATE 24000
#define TTS_MAX_BYTES (TTS_RATE * 2 * 60)
static const char *TAG = "MiMoTTS";

#ifndef CFG_MIMO_TTS_VOICE
#define CFG_MIMO_TTS_VOICE "冰糖"
#endif
#ifndef CFG_MIMO_TTS_STYLE
#define CFG_MIMO_TTS_STYLE "中文女声，像现场实验助教。语速稍快，咬字清楚，不要拖腔，不要夸张情绪；数字和单位按口语自然读。"
#endif
static portMUX_TYPE s_voice_lock = portMUX_INITIALIZER_UNLOCKED;
static mimo_tts_voice_config_t s_voice = {
    .voice = CFG_MIMO_TTS_VOICE, .style = CFG_MIMO_TTS_STYLE,
};

esp_err_t mimo_tts_set_voice(const char *voice, const char *style)
{
    static const char *const supported[] = {
        "茉莉", "冰糖", "苏打", "白桦", "Mia", "Chloe", "Milo", "Dean", "mimo_default"
    };
    if (!voice || !style || strlen(style) >= sizeof(s_voice.style)) return ESP_ERR_INVALID_ARG;
    bool found = false;
    for (size_t i = 0; i < sizeof(supported)/sizeof(supported[0]); ++i)
        if (!strcmp(voice, supported[i])) { found = true; break; }
    if (!found) return ESP_ERR_INVALID_ARG;
    mimo_tts_voice_config_t next = {0};
    strlcpy(next.voice, voice, sizeof(next.voice));
    strlcpy(next.style, style, sizeof(next.style));
    portENTER_CRITICAL(&s_voice_lock);
    s_voice = next;
    portEXIT_CRITICAL(&s_voice_lock);
    return ESP_OK;
}

esp_err_t mimo_tts_get_voice(mimo_tts_voice_config_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&s_voice_lock);
    *out = s_voice;
    portEXIT_CRITICAL(&s_voice_lock);
    return ESP_OK;
}

esp_err_t mimo_tts_init(void)
{
    mimo_tts_voice_config_t voice;
    mimo_tts_get_voice(&voice);
    ESP_LOGI(TAG, "SSE PCM16LE mono at 24000 Hz; voice=%s", voice.voice);
    return ESP_OK;
}
bool mimo_tts_is_ready(void) { return CFG_MIMO_API_KEY[0] != '\0'; }

typedef struct {
    mimo_tts_pcm_cb_t callback;
    voice_cancel_fn_t cancelled;
    void *user;
    size_t bytes;
    int64_t started;
    bool first, have_odd;
    uint8_t odd;
} tts_stream_ctx_t;

static bool tts_cancelled(void *arg)
{
    tts_stream_ctx_t *t = arg;
    return t->cancelled && t->cancelled(t->user);
}

static esp_err_t on_tts_data(const char *data, size_t len, void *arg)
{
    (void)len;
    tts_stream_ctx_t *t = arg;
    cJSON *root = cJSON_Parse(data);
    if (!root) return ESP_ERR_INVALID_RESPONSE;
    if (cJSON_GetObjectItem(root, "error")) { cJSON_Delete(root); return ESP_FAIL; }
    cJSON *choice = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "choices"), 0);
    cJSON *delta = cJSON_GetObjectItem(choice, "delta");
    cJSON *audio = cJSON_GetObjectItem(delta, "audio");
    const char *b64 = cJSON_GetStringValue(cJSON_GetObjectItem(audio, "data"));
    if (!b64 || !b64[0]) { cJSON_Delete(root); return ESP_OK; }
    size_t need = 0;
    int rc = mbedtls_base64_decode(NULL, 0, &need, (const unsigned char *)b64, strlen(b64));
    if (rc != MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL || need == 0 ||
        t->bytes + need > TTS_MAX_BYTES) { cJSON_Delete(root); return ESP_ERR_INVALID_SIZE; }
    uint8_t *pcm = heap_caps_malloc(need + 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pcm) { cJSON_Delete(root); return ESP_ERR_NO_MEM; }
    size_t prefix = t->have_odd ? 1 : 0, decoded = 0;
    if (prefix) pcm[0] = t->odd;
    rc = mbedtls_base64_decode(pcm + prefix, need, &decoded,
                               (const unsigned char *)b64, strlen(b64));
    cJSON_Delete(root);
    if (rc != 0) { free(pcm); return ESP_ERR_INVALID_RESPONSE; }
    t->bytes += decoded;
    decoded += prefix;
    t->have_odd = (decoded & 1) != 0;
    if (t->have_odd) t->odd = pcm[decoded - 1];
    decoded &= ~(size_t)1;
    if (!t->first && decoded) {
        t->first = true;
        ESP_LOGI(TAG, "first_pcm_ms=%lld", (long long)((esp_timer_get_time() - t->started) / 1000));
    }
    esp_err_t ret = decoded ? t->callback(pcm, decoded, TTS_RATE, t->user) : ESP_OK;
    free(pcm);
    return ret;
}

esp_err_t mimo_tts_stream(const char *text, mimo_tts_pcm_cb_t callback,
                         voice_cancel_fn_t cancelled, void *user)
{
    if (!text || !text[0] || strlen(text) > 2048 || !callback) return ESP_ERR_INVALID_ARG;
    mimo_tts_voice_config_t voice;
    mimo_tts_get_voice(&voice);
    cJSON *root = cJSON_CreateObject();
    if (!root) return ESP_ERR_NO_MEM;
    cJSON *messages = cJSON_AddArrayToObject(root, "messages");
    cJSON *style = cJSON_CreateObject(), *message = cJSON_CreateObject();
    if (!messages || !style || !message) {
        cJSON_Delete(style); cJSON_Delete(message); cJSON_Delete(root); return ESP_ERR_NO_MEM;
    }
    cJSON_AddItemToArray(messages, style);
    cJSON_AddItemToArray(messages, message);
    cJSON_AddStringToObject(style, "role", "user");
    cJSON_AddStringToObject(style, "content", voice.style);
    cJSON_AddStringToObject(message, "role", "assistant");
    cJSON_AddStringToObject(message, "content", text);
    cJSON_AddStringToObject(root, "model", "mimo-v2.5-tts");
    cJSON_AddBoolToObject(root, "stream", true);
    cJSON *audio = cJSON_AddObjectToObject(root, "audio");
    if (!audio) { cJSON_Delete(root); return ESP_ERR_NO_MEM; }
    cJSON_AddStringToObject(audio, "format", "pcm16");
    cJSON_AddStringToObject(audio, "voice", voice.voice);
    /* Do not send an undocumented sample_rate override. */
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return ESP_ERR_NO_MEM;
    tts_stream_ctx_t ctx = {.callback = callback, .cancelled = cancelled, .user = user,
                            .started = esp_timer_get_time()};
    esp_err_t ret = voice_http_sse_post(CFG_MIMO_API_HOST, "/v1/chat/completions",
                    CFG_MIMO_API_KEY, json, on_tts_data, tts_cancelled, &ctx);
    free(json);
    if (ret == ESP_OK && (!ctx.bytes || ctx.have_odd)) ret = ESP_ERR_INVALID_RESPONSE;
    ESP_LOGI(TAG, "done err=%s bytes=%u total_ms=%lld", esp_err_to_name(ret),
             (unsigned)ctx.bytes, (long long)((esp_timer_get_time() - ctx.started) / 1000));
    return ret;
}

typedef struct { uint8_t *pcm; size_t len; } collect_ctx_t;
static esp_err_t collect_pcm(const uint8_t *pcm, size_t len, uint32_t rate, void *arg)
{
    (void)rate;
    collect_ctx_t *c = arg;
    uint8_t *next = heap_caps_realloc(c->pcm, c->len + len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!next) return ESP_ERR_NO_MEM;
    memcpy(next + c->len, pcm, len); c->pcm = next; c->len += len;
    return ESP_OK;
}

esp_err_t mimo_tts_speak(const char *text, uint8_t **pcm_out, size_t *len_out)
{
    if (!pcm_out || !len_out) return ESP_ERR_INVALID_ARG;
    *pcm_out = NULL; *len_out = 0;
    collect_ctx_t ctx = {0};
    esp_err_t ret = mimo_tts_stream(text, collect_pcm, NULL, &ctx);
    if (ret != ESP_OK) { free(ctx.pcm); return ret; }
    *pcm_out = ctx.pcm; *len_out = ctx.len;
    return ESP_OK;
}

typedef struct { char *text; mimo_tts_cb_t callback; } async_ctx_t;
static void async_task(void *arg)
{
    async_ctx_t *ctx = arg;
    uint8_t *pcm = NULL; size_t len = 0;
    esp_err_t ret = mimo_tts_speak(ctx->text, &pcm, &len);
    ctx->callback(ret, pcm, len);
    free(pcm); free(ctx->text); free(ctx);
    vTaskDeleteWithCaps(NULL);
}
esp_err_t mimo_tts_speak_async(const char *text, mimo_tts_cb_t callback)
{
    if (!text || !callback) return ESP_ERR_INVALID_ARG;
    async_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return ESP_ERR_NO_MEM;
    ctx->text = strdup(text); ctx->callback = callback;
    if (!ctx->text || xTaskCreateWithCaps(async_task, "tts_legacy", 12288, ctx, 4,
        NULL, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        free(ctx->text); free(ctx); return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
