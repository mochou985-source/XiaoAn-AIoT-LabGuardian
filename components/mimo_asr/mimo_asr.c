/* ================================================================
 * mimo_asr.c — MiMo ASR via OpenAI-compatible Chat Completions
 * ----------------------------------------------------------------
 * POST https://api.xiaomimimo.com/v1/chat/completions
 * Header: api-key: $MIMO_API_KEY
 * Body: model=mimo-v2.5-asr, messages[].content[].input_audio
 * ================================================================ */

#include "mimo_asr.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "mbedtls/base64.h"
#include "project_config.h"

static const char *TAG = "MiMoASR";

#define ASR_HOST       CFG_MIMO_API_HOST
#define ASR_PATH       "/v1/chat/completions"
#define ASR_MODEL      "mimo-v2.5-asr"
#define ASR_TIMEOUT_MS 20000

esp_err_t mimo_asr_init(void)
{
    ESP_LOGI(TAG, "MiMo ASR ready (host=%s model=%s)", ASR_HOST, ASR_MODEL);
    return ESP_OK;
}

static void make_wav_header(uint8_t *hdr, size_t pcm_bytes)
{
    uint32_t sr = 16000;
    uint16_t bps = 16;
    uint16_t ch = 1;
    uint32_t data_size = (uint32_t)pcm_bytes;
    uint32_t byte_rate = sr * ch * bps / 8;
    uint16_t block_align = ch * bps / 8;
    uint32_t chunk_size = 36 + data_size;

    memcpy(hdr, "RIFF", 4);
    memcpy(hdr + 4, &chunk_size, 4);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    uint32_t sub1 = 16;
    uint16_t fmt = 1;
    memcpy(hdr + 16, &sub1, 4);
    memcpy(hdr + 20, &fmt, 2);
    memcpy(hdr + 22, &ch, 2);
    memcpy(hdr + 24, &sr, 4);
    memcpy(hdr + 28, &byte_rate, 4);
    memcpy(hdr + 32, &block_align, 2);
    memcpy(hdr + 34, &bps, 2);
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &data_size, 4);
}

static esp_err_t b64_encode_spiram(const uint8_t *data, size_t len, char **out)
{
    if (!data || !out) return ESP_ERR_INVALID_ARG;
    *out = NULL;

    size_t need = 0;
    int rc = mbedtls_base64_encode(NULL, 0, &need, data, len);
    if (rc != MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL || need == 0) {
        return ESP_FAIL;
    }

    char *b64 = heap_caps_malloc(need + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b64) return ESP_ERR_NO_MEM;

    size_t olen = 0;
    rc = mbedtls_base64_encode((unsigned char *)b64, need, &olen, data, len);
    if (rc != 0) {
        free(b64);
        return ESP_FAIL;
    }
    b64[olen] = '\0';
    *out = b64;
    return ESP_OK;
}

static char *build_asr_json(const uint8_t *wav, size_t wav_len)
{
    char *b64 = NULL;
    if (b64_encode_spiram(wav, wav_len, &b64) != ESP_OK) return NULL;

    const char *prefix = "data:audio/wav;base64,";
    size_t data_url_len = strlen(prefix) + strlen(b64) + 1;
    char *data_url = heap_caps_malloc(data_url_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!data_url) {
        free(b64);
        return NULL;
    }
    strcpy(data_url, prefix);
    strcat(data_url, b64);
    free(b64);

    cJSON *root = cJSON_CreateObject();
    cJSON *messages = cJSON_CreateArray();
    cJSON *msg = cJSON_CreateObject();
    cJSON *content = cJSON_CreateArray();
    cJSON *part = cJSON_CreateObject();
    cJSON *audio = cJSON_CreateObject();
    cJSON *opts = cJSON_CreateObject();
    if (!root || !messages || !msg || !content || !part || !audio || !opts) {
        cJSON_Delete(root);
        free(data_url);
        return NULL;
    }

    cJSON_AddStringToObject(root, "model", ASR_MODEL);
    cJSON_AddBoolToObject(root, "stream", true);
    cJSON_AddStringToObject(msg, "role", "user");
    cJSON_AddStringToObject(part, "type", "input_audio");
    cJSON_AddStringToObject(audio, "data", data_url);
    cJSON_AddStringToObject(audio, "format", "wav");
    cJSON_AddItemToObject(part, "input_audio", audio);
    cJSON_AddItemToArray(content, part);
    cJSON_AddItemToObject(msg, "content", content);
    cJSON_AddItemToArray(messages, msg);
    cJSON_AddItemToObject(root, "messages", messages);
    cJSON_AddStringToObject(opts, "language", "zh");
    cJSON_AddItemToObject(root, "asr_options", opts);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    free(data_url);
    return json;
}

typedef struct {
    char *text; size_t capacity, length;
    voice_cancel_fn_t cancelled; void *user;
} asr_stream_ctx_t;
static bool asr_cancelled(void *arg)
{
    asr_stream_ctx_t *ctx = arg;
    return ctx->cancelled && ctx->cancelled(ctx->user);
}
static esp_err_t on_asr_delta(const char *data, size_t len, void *arg)
{
    (void)len;
    asr_stream_ctx_t *ctx = arg;
    cJSON *root = cJSON_Parse(data);
    if (!root) return ESP_ERR_INVALID_RESPONSE;
    if (cJSON_GetObjectItem(root, "error")) { cJSON_Delete(root); return ESP_FAIL; }
    cJSON *choice = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "choices"), 0);
    cJSON *delta = cJSON_GetObjectItem(choice, "delta");
    const char *part = cJSON_GetStringValue(cJSON_GetObjectItem(delta, "content"));
    esp_err_t ret = ESP_OK;
    if (part) {
        size_t part_len = strlen(part);
        if (ctx->length + part_len >= ctx->capacity) ret = ESP_ERR_INVALID_SIZE;
        else {
            memcpy(ctx->text + ctx->length, part, part_len + 1);
            ctx->length += part_len;
        }
    }
    const char *finish = cJSON_GetStringValue(cJSON_GetObjectItem(choice, "finish_reason"));
    if (finish && strcmp(finish, "stop")) ret = ESP_ERR_INVALID_RESPONSE;
    cJSON_Delete(root);
    return ret;
}

esp_err_t mimo_asr_recognize(const uint8_t *pcm, size_t pcm_len,
                            char *text, size_t capacity,
                            voice_cancel_fn_t cancelled, void *user)
{
    if (!pcm || !pcm_len || pcm_len > 16000 * 2 * 20 || (pcm_len & 1) ||
        !text || capacity < 2) return ESP_ERR_INVALID_ARG;
    text[0] = 0;
    if (cancelled && cancelled(user)) return ESP_ERR_INVALID_STATE;
    /* This API takes one completed recording. SSE affects transcription output
     * only; it is not a realtime microphone-upload protocol. */
    size_t wav_len = pcm_len + 44;
    uint8_t *wav = heap_caps_malloc(wav_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!wav) return ESP_ERR_NO_MEM;
    make_wav_header(wav, pcm_len);
    memcpy(wav + 44, pcm, pcm_len);
    char *json = build_asr_json(wav, wav_len);
    free(wav);
    if (!json) return ESP_ERR_NO_MEM;
    asr_stream_ctx_t ctx = {.text = text, .capacity = capacity,
                            .cancelled = cancelled, .user = user};
    int64_t started = esp_timer_get_time();
    esp_err_t ret = voice_http_sse_post(ASR_HOST, ASR_PATH, CFG_MIMO_API_KEY,
                    json, on_asr_delta, asr_cancelled, &ctx);
    free(json);
    if (ret == ESP_OK && !ctx.length) ret = ESP_ERR_INVALID_RESPONSE;
    if (ret != ESP_OK) text[0] = 0;
    ESP_LOGI(TAG, "done err=%s duration_ms=%lld text_bytes=%u", esp_err_to_name(ret),
        (long long)((esp_timer_get_time() - started) / 1000), (unsigned)ctx.length);
    return ret;
}

typedef struct { uint8_t *pcm; size_t len; mimo_asr_cb_t callback; } asr_async_ctx_t;
static void asr_task(void *arg)
{
    asr_async_ctx_t *ctx = arg;
    char *text = heap_caps_calloc(1, 1536, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    esp_err_t ret = text ? mimo_asr_recognize(ctx->pcm, ctx->len, text, 1536, NULL, NULL) : ESP_ERR_NO_MEM;
    ctx->callback(ret, ret == ESP_OK ? text : NULL);
    free(text); free(ctx->pcm); free(ctx);
    vTaskDeleteWithCaps(NULL);
}

esp_err_t mimo_asr_recognize_async(const uint8_t *pcm, size_t pcm_len, mimo_asr_cb_t callback)
{
    if (!pcm || !pcm_len || pcm_len > 16000 * 2 * 20 || (pcm_len & 1) || !callback)
        return ESP_ERR_INVALID_ARG;
    asr_async_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return ESP_ERR_NO_MEM;
    ctx->pcm = heap_caps_malloc(pcm_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!ctx->pcm) { free(ctx); return ESP_ERR_NO_MEM; }
    memcpy(ctx->pcm, pcm, pcm_len); ctx->len = pcm_len; ctx->callback = callback;
    if (xTaskCreateWithCaps(asr_task, "mimo_asr", 16384, ctx, 4, NULL,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        free(ctx->pcm); free(ctx); return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
