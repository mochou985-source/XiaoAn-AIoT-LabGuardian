/* ================================================================
 * asr_client.c — 百度短语音识别 HTTP 客户端
 * ----------------------------------------------------------------
 * 步骤1: OAuth 获取 access_token（缓存 24 小时）
 * 步骤2: RAW POST 16kHz mono PCM → 直接返回文字
 * ================================================================ */

#include "asr_client.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "project_config.h"

static const char *TAG = "ASR";

#define BAIDU_APP_ID     "123286700"
#define BAIDU_API_KEY    "VgsNNcMN5o5XauPGSc1BN6Gl"
#define BAIDU_SECRET_KEY "PnZW8AgTLlbXjXHcDIAyJbu8UAqEcWCu"
#define BAIDU_TOKEN_HOST "aip.baidubce.com"
#define BAIDU_TOKEN_PATH "/oauth/2.0/token"
#define BAIDU_ASR_HOST   "vop.baidu.com"
#if CFG_BAIDU_ASR_USE_FAST
#define BAIDU_ASR_PATH   "/pro_api"
#define BAIDU_ASR_PID    80001
#define BAIDU_ASR_MODE   "fast"
#else
#define BAIDU_ASR_PATH   "/server_api"
#define BAIDU_ASR_PID    1537
#define BAIDU_ASR_MODE   "standard"
#endif

/* ── Token 缓存（24 小时有效） ─────────────────────────────────── */
static char  s_token[256] = {0};
static int64_t s_token_expire = 0;

/* Keep cloud-task stacks and audio copies out of scarce internal SRAM.  TLS,
 * ESP-Hosted SDIO and USB DMA all require internal/DMA-capable blocks; using a
 * normal FreeRTOS task here previously left the largest internal block around
 * 15 KB and the ASR TLS handshake could time out before sending any audio. */
#define ASR_TASK_STACK_BYTES 10240

static void *asr_psram_calloc(size_t count, size_t size)
{
    return heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void *asr_psram_malloc(size_t size)
{
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* Baidu expects signed 16-bit mono PCM.  Remove the DC component and gently
 * lift quiet speech without turning room noise into a clipped signal.  This
 * is deliberately much lighter than a generic AGC: loud recordings are left
 * at unity gain and gain is capped at 2.5x with peak headroom. */
static void prepare_pcm16_for_asr(uint8_t *pcm, size_t pcm_len)
{
    if (!pcm || pcm_len < 320 || (pcm_len & 1U)) return;

    int16_t *samples = (int16_t *)pcm;
    size_t count = pcm_len / sizeof(int16_t);
    int64_t sum = 0;
    for (size_t i = 0; i < count; ++i) sum += samples[i];
    int32_t dc = (int32_t)(sum / (int64_t)count);

    int64_t sum_sq = 0;
    int32_t peak = 0;
    for (size_t i = 0; i < count; ++i) {
        int32_t centered = (int32_t)samples[i] - dc;
        int32_t magnitude = centered < 0 ? -centered : centered;
        if (magnitude > peak) peak = magnitude;
        sum_sq += (int64_t)centered * centered;
    }

    float rms = (float)sqrt((double)sum_sq / (double)count);
    float gain = 1.0f;
    if (rms >= 100.0f && rms < 900.0f) {
        gain = 900.0f / rms;
        if (gain > 2.5f) gain = 2.5f;
        if (peak > 0) {
            float peak_gain = 28000.0f / (float)peak;
            if (gain > peak_gain) gain = peak_gain;
        }
        if (gain < 1.0f) gain = 1.0f;
    }

    for (size_t i = 0; i < count; ++i) {
        int32_t value = (int32_t)(((int32_t)samples[i] - dc) * gain);
        if (value > 32767) value = 32767;
        if (value < -32768) value = -32768;
        samples[i] = (int16_t)value;
    }
    ESP_LOGI(TAG, "Audio prep: dc=%ld rms=%.0f gain=%.2f peak=%ld",
             (long)dc, (double)rms, (double)gain, (long)peak);
}

static void log_asr_heap(const char *stage)
{
    ESP_LOGI(TAG, "%s heap: internal=%u largest=%u psram=%u",
             stage ? stage : "ASR",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

/* ── HTTP 事件回调 ──────────────────────────────────────────────── */
typedef struct {
    char  *buf;
    int    capacity;
    int    len;
    bool   error;
} http_ctx_t;

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    http_ctx_t *ctx = (http_ctx_t *)evt->user_data;
    if (!ctx) return ESP_OK;
    switch (evt->event_id) {
    case HTTP_EVENT_ON_DATA:
        {
            int remain = ctx->capacity - ctx->len - 1;
            int copy   = (evt->data_len < remain) ? evt->data_len : remain;
            if (copy > 0) {
                memcpy(ctx->buf + ctx->len, evt->data, copy);
                ctx->len += copy;
                ctx->buf[ctx->len] = '\0';
            }
        }
        break;
    case HTTP_EVENT_ERROR:
        ctx->error = true;
        break;
    default:
        break;
    }
    return ESP_OK;
}

/* ── 获取 access_token ─────────────────────────────────────────── */
static esp_err_t get_token(void)
{
    /* token 未过期直接复用 */
    int64_t now = esp_timer_get_time() / 1000000;
    if (s_token[0] && now < s_token_expire) {
        return ESP_OK;
    }

    char query[256];
    snprintf(query, sizeof(query),
             "grant_type=client_credentials&client_id=%s&client_secret=%s",
             BAIDU_API_KEY, BAIDU_SECRET_KEY);

    http_ctx_t tctx = { .buf = asr_psram_calloc(1, 2048), .capacity = 2048, .len = 0, .error = false };
    if (!tctx.buf) return ESP_ERR_NO_MEM;

    esp_http_client_config_t cfg = {
        .host              = BAIDU_TOKEN_HOST,
        .path              = BAIDU_TOKEN_PATH,
        .query             = query,
        .transport_type    = HTTP_TRANSPORT_OVER_SSL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size       = 512,
        .buffer_size_tx    = 512,
        .timeout_ms        = 10000,
        .event_handler     = http_event_handler,
        .user_data         = &tctx,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        ESP_LOGE(TAG, "Token HTTP client allocation failed");
        free(tctx.buf);
        return ESP_ERR_NO_MEM;
    }
    esp_http_client_set_method(client, HTTP_METHOD_POST);

    log_asr_heap("before token");
    ESP_LOGI(TAG, "Token request: %s%s", BAIDU_TOKEN_HOST, BAIDU_TOKEN_PATH);
    esp_err_t ret = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    /* OAuth responses contain a bearer token.  Log metadata only; serial
     * output is routinely captured during demos and must not expose it. */
    ESP_LOGI(TAG, "Token HTTP: %d (%d bytes)", status, tctx.len);
    esp_http_client_cleanup(client);

    if (ret != ESP_OK || status != 200 || tctx.len == 0) {
        log_asr_heap("token failed");
        ESP_LOGE(TAG, "Token failed: err=%d status=%d", ret, status);
        free(tctx.buf);
        bool network_error = ret == ESP_ERR_HTTP_CONNECT ||
                             ret == ESP_ERR_TIMEOUT || status == 0;
        return network_error ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(tctx.buf);
    free(tctx.buf);
    if (!root) return ESP_FAIL;

    cJSON *access = cJSON_GetObjectItem(root, "access_token");
    cJSON *expire = cJSON_GetObjectItem(root, "expires_in");
    if (cJSON_IsString(access)) {
        strncpy(s_token, access->valuestring, sizeof(s_token) - 1);
        int expires = cJSON_IsNumber(expire) ? (int)expire->valueint : 86400;
        s_token_expire = now + expires - 3600;  /* 提前1小时刷新 */
        ESP_LOGI(TAG, "Token obtained; expires in %ds", expires);
    }
    cJSON_Delete(root);
    return s_token[0] ? ESP_OK : ESP_FAIL;
}

/* ── 异步 ASR 任务 ─────────────────────────────────────────────── */
typedef struct {
    uint8_t        *pcm;
    size_t          pcm_len;
    asr_result_cb_t cb;
} asr_ctx_t;

static void asr_task(void *arg)
{
    asr_ctx_t *ctx = (asr_ctx_t *)arg;
    esp_err_t ret = ESP_FAIL;

    /* 获取 token */
    esp_err_t token_ret = get_token();
    if (token_ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get Baidu token: %s", esp_err_to_name(token_ret));
        free(ctx->pcm);
        if (ctx->cb) ctx->cb(token_ret, NULL);
        free(ctx);
        vTaskDeleteWithCaps(NULL);
        return;
    }

    /* 百度官方 RAW 方式直接把 PCM 放进 HTTP body，避免 PCM -> Base64
     * -> cJSON -> JSON string 造成三份大内存副本。 */
    char query[512];
    if (CFG_BAIDU_ASR_LM_ID > 0) {
        snprintf(query, sizeof(query),
                 "dev_pid=%d&lm_id=%d&cuid=%s&token=%s",
                 BAIDU_ASR_PID, CFG_BAIDU_ASR_LM_ID, BAIDU_APP_ID, s_token);
    } else {
        snprintf(query, sizeof(query),
                 "dev_pid=%d&cuid=%s&token=%s",
                 BAIDU_ASR_PID, BAIDU_APP_ID, s_token);
    }

    http_ctx_t http_ctx = { .buf = asr_psram_calloc(1, 2048), .capacity = 2048, .len = 0, .error = false };
    if (!http_ctx.buf) {
        free(ctx->pcm);
        if (ctx->cb) ctx->cb(ESP_ERR_NO_MEM, NULL);
        free(ctx);
        vTaskDeleteWithCaps(NULL);
        return;
    }

    esp_http_client_config_t cfg = {
        .host              = BAIDU_ASR_HOST,
        .path              = BAIDU_ASR_PATH,
        .query             = query,
        .transport_type    = HTTP_TRANSPORT_OVER_SSL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .skip_cert_common_name_check = false,
        .buffer_size       = 1024,
        .buffer_size_tx    = 2048,
        .timeout_ms        = 12000,
        .event_handler     = http_event_handler,
        .user_data         = &http_ctx,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        ESP_LOGE(TAG, "ASR HTTP client allocation failed");
        free(http_ctx.buf);
        free(ctx->pcm);
        if (ctx->cb) ctx->cb(ESP_ERR_NO_MEM, NULL);
        free(ctx);
        vTaskDeleteWithCaps(NULL);
        return;
    }
    esp_http_client_set_method(client, HTTP_METHOD_POST);
    esp_http_client_set_header(client, "Content-Type", "audio/pcm;rate=16000");
    esp_http_client_set_post_field(client, (const char *)ctx->pcm, (int)ctx->pcm_len);

    ESP_LOGI(TAG, "Baidu ASR %s RAW: %d PCM bytes at 16kHz → POST",
             BAIDU_ASR_MODE, (int)ctx->pcm_len);

    log_asr_heap("before asr post");
    int64_t t0 = esp_timer_get_time();
    int status = 0;
    for (int attempt = 1; attempt <= 2; ++attempt) {
        http_ctx.len = 0;
        http_ctx.error = false;
        http_ctx.buf[0] = '\0';
        ret = esp_http_client_perform(client);
        status = esp_http_client_get_status_code(client);
        if (ret == ESP_OK && status == 200) break;
        ESP_LOGW(TAG, "ASR POST attempt %d/2 failed: %s, HTTP %d",
                 attempt, esp_err_to_name(ret), status);
        if (attempt < 2 &&
                (ret == ESP_ERR_HTTP_CONNECT || ret == ESP_ERR_TIMEOUT)) {
            esp_http_client_close(client);
            vTaskDelay(pdMS_TO_TICKS(300));
            continue;
        }
        break;
    }
    int64_t dt = esp_timer_get_time() - t0;

    ESP_LOGI(TAG, "Baidu ASR → HTTP %d (%lld ms, %d bytes)",
             status, (long long)(dt / 1000), http_ctx.len);
    if (http_ctx.len > 0) ESP_LOGD(TAG, "Baidu raw: %.256s", http_ctx.buf);

    esp_http_client_cleanup(client);
    free(ctx->pcm);
    ctx->pcm = NULL;

    if (ret != ESP_OK || status != 200) {
        log_asr_heap("asr post failed");
        ESP_LOGE(TAG, "Baidu ASR HTTP failed: %d/%d", ret, status);
        free(http_ctx.buf);
        if (ctx->cb) {
            bool network_error = ret == ESP_ERR_HTTP_CONNECT ||
                                 ret == ESP_ERR_TIMEOUT || status == 0;
            ctx->cb(network_error ? ESP_ERR_TIMEOUT : ESP_FAIL, NULL);
        }
        free(ctx);
        vTaskDeleteWithCaps(NULL);
        return;
    }

    /* 解析：err_no==0 && result[0] */
    cJSON *resp = cJSON_Parse(http_ctx.buf);
    free(http_ctx.buf);
    if (!resp) {
        if (ctx->cb) ctx->cb(ESP_FAIL, NULL);
        free(ctx);
        vTaskDeleteWithCaps(NULL);
        return;
    }

    cJSON *err_no = cJSON_GetObjectItem(resp, "err_no");
    if (cJSON_IsNumber(err_no) && err_no->valueint == 0) {
        cJSON *result = cJSON_GetObjectItem(resp, "result");
        if (cJSON_IsArray(result) && cJSON_GetArraySize(result) > 0) {
            cJSON *text = cJSON_GetArrayItem(result, 0);
            if (cJSON_IsString(text) && text->valuestring[0]) {
                ESP_LOGI(TAG, "Baidu ASR result: \"%s\"", text->valuestring);
                if (ctx->cb) ctx->cb(ESP_OK, text->valuestring);
                cJSON_Delete(resp);
                free(ctx);
                vTaskDeleteWithCaps(NULL);
                return;
            }
        }
    } else {
        cJSON *msg = cJSON_GetObjectItem(resp, "err_msg");
        ESP_LOGW(TAG, "Baidu ASR err: err_no=%d msg=%s",
                 err_no ? (int)err_no->valueint : -1,
                 cJSON_IsString(msg) ? msg->valuestring : "?");
    }
    cJSON_Delete(resp);
    if (ctx->cb) ctx->cb(ESP_FAIL, NULL);
    free(ctx);
    vTaskDeleteWithCaps(NULL);
}

/* ══════════════════════════════════════════════════════════════════
 * Public API
 * ══════════════════════════════════════════════════════════════════ */

esp_err_t asr_client_init(void)
{
    ESP_LOGI(TAG, "Baidu ASR client ready (appid=%s)", BAIDU_APP_ID);
    return ESP_OK;
}

esp_err_t asr_client_recognize_async(const uint8_t *pcm_data, size_t pcm_len,
                                      asr_result_cb_t cb)
{
    if (!pcm_data || pcm_len == 0) return ESP_ERR_INVALID_ARG;

    asr_ctx_t *ctx = asr_psram_calloc(1, sizeof(asr_ctx_t));
    if (!ctx) return ESP_ERR_NO_MEM;
    ctx->pcm = asr_psram_malloc(pcm_len);
    if (!ctx->pcm) { free(ctx); return ESP_ERR_NO_MEM; }
    memcpy(ctx->pcm, pcm_data, pcm_len);
    prepare_pcm16_for_asr(ctx->pcm, pcm_len);
    ctx->pcm_len = pcm_len;
    ctx->cb = cb;

    if (xTaskCreateWithCaps(asr_task, "asr_task", ASR_TASK_STACK_BYTES,
                            ctx, 5, NULL,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        free(ctx->pcm); free(ctx); return ESP_FAIL;
    }
    return ESP_OK;
}
