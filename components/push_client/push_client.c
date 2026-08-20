/* ================================================================
 * push_client.c — Server酱 HTTP POST 推送
 * ----------------------------------------------------------------
 * 通过 esp_http_client 发送 form 表单到 Server酱 API。
 * HTTP POST 在独立短任务中执行，避免耗尽调用方任务栈。
 * ================================================================ */

#include "push_client.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "project_config.h"

static const char *TAG = "PushClient";

/* ── 任务上下文（堆分配，包含所有缓冲区，任务自释放） ── */
typedef struct {
    char title[512];
    char content[2048];
    /* Every source byte can expand to "%XX".  Encoding directly into the
     * final form buffer both covers the full two input fields and uses less
     * heap than keeping two intermediate encoded copies. */
    char post_data[3 * (512 + 2048) + 32];
    push_result_cb_t result_cb;
    void *result_ctx;
} push_ctx_t;

typedef struct {
    char title[512];
    char content[2048];
    push_result_cb_t result_cb;
    void *result_ctx;
} push_request_t;

#define PUSH_PENDING_DEPTH 2
#define PUSH_MAX_ATTEMPTS  3U

static SemaphoreHandle_t s_push_lock = NULL;
static bool s_push_active = false;
static bool s_push_paused = false;
static push_request_t s_pending[PUSH_PENDING_DEPTH];
static unsigned s_pending_head = 0;
static unsigned s_pending_count = 0;

static void push_task(void *arg);

static bool push_should_retry(esp_err_t err, int status)
{
    if (err != ESP_OK || status == 0) return true;
    return status == 408 || status == 429 || (status >= 500 && status <= 599);
}

static TickType_t push_retry_delay(unsigned completed_attempts)
{
    return pdMS_TO_TICKS(completed_attempts == 1 ? 400 : 1000);
}

/* Caller holds s_push_lock.  The request stays queued when allocation or task
 * creation fails, so a later request/resume can retry without spawning an
 * unbounded number of TLS tasks. */
static bool push_start_next_locked(void)
{
    if (s_push_paused || s_push_active || s_pending_count == 0) return true;

    push_ctx_t *ctx = calloc(1, sizeof(push_ctx_t));
    if (!ctx) {
        ESP_LOGE(TAG, "Push worker alloc failed; request retained");
        return false;
    }

    push_request_t *request = &s_pending[s_pending_head];
    strncpy(ctx->title, request->title, sizeof(ctx->title) - 1);
    strncpy(ctx->content, request->content, sizeof(ctx->content) - 1);
    ctx->result_cb = request->result_cb;
    ctx->result_ctx = request->result_ctx;

    s_push_active = true;
    if (xTaskCreate(push_task, "push_notify", 12288, ctx, 3, NULL) != pdPASS) {
        s_push_active = false;
        ESP_LOGE(TAG, "Push task create failed; request retained");
        free(ctx);
        return false;
    }

    s_pending_head = (s_pending_head + 1) % PUSH_PENDING_DEPTH;
    s_pending_count--;
    return true;
}

/* ── 简易 URL 编码器 ── */
static void url_encode(const char *src, char *dst, size_t dst_len)
{
    static const char *hex = "0123456789ABCDEF";
    if (!src || !dst || dst_len == 0) return;
    size_t pos = 0;
    while (*src && pos + 1 < dst_len) {
        unsigned char c = (unsigned char)*src;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[pos++] = (char)c;
        } else if (c == ' ') {
            dst[pos++] = '+';
        } else {
            if (pos + 3 < dst_len) {
                dst[pos++] = '%';
                dst[pos++] = hex[(c >> 4) & 0xF];
                dst[pos++] = hex[c & 0xF];
            } else {
                break;
            }
        }
        src++;
    }
    dst[pos] = '\0';
}

/* ── 后台推送任务：独立栈执行 HTTP POST → 自销毁 ── */
static void push_task(void *arg)
{
    push_ctx_t *ctx = (push_ctx_t *)arg;

    while (1) {
        memset(ctx->post_data, 0, sizeof(ctx->post_data));
        size_t pos = (size_t)snprintf(ctx->post_data, sizeof(ctx->post_data),
                                      "title=");
        url_encode(ctx->title, ctx->post_data + pos,
                   sizeof(ctx->post_data) - pos);
        pos = strlen(ctx->post_data);
        int separator = snprintf(ctx->post_data + pos,
                                 sizeof(ctx->post_data) - pos, "&desp=");
        if (separator > 0) pos += (size_t)separator;
        url_encode(ctx->content, ctx->post_data + pos,
                   sizeof(ctx->post_data) - pos);
        int post_len = (int)strlen(ctx->post_data);

        esp_http_client_config_t cfg = {
            .url                         = SERVER_CHAN_URL,
            .transport_type              = HTTP_TRANSPORT_OVER_SSL,
            .crt_bundle_attach           = esp_crt_bundle_attach,
            .skip_cert_common_name_check = false,
            .buffer_size                 = 1024,
            .buffer_size_tx              = 1024,
            .timeout_ms                  = 5000,
        };
        esp_err_t err = ESP_ERR_NO_MEM;
        int status = 0;
        unsigned attempts = 0;

        for (attempts = 1; attempts <= PUSH_MAX_ATTEMPTS; attempts++) {
            esp_http_client_handle_t client = esp_http_client_init(&cfg);
            err = ESP_ERR_NO_MEM;
            status = 0;

            if (!client) {
                ESP_LOGE(TAG, "Push HTTP client alloc failed (attempt %u/%u)",
                         attempts, PUSH_MAX_ATTEMPTS);
            } else {
                esp_http_client_set_method(client, HTTP_METHOD_POST);
                esp_http_client_set_header(client, "Content-Type",
                                           "application/x-www-form-urlencoded");
                esp_http_client_set_post_field(client, ctx->post_data, post_len);
                err = esp_http_client_perform(client);
                status = esp_http_client_get_status_code(client);
                esp_http_client_cleanup(client);
            }

            if (err == ESP_OK && status == 200) break;
            if (attempts >= PUSH_MAX_ATTEMPTS || !push_should_retry(err, status)) break;

            TickType_t delay = push_retry_delay(attempts);
            ESP_LOGW(TAG,
                     "Push retry %u/%u after err=%d status=%d, delay=%u ms",
                     attempts + 1, PUSH_MAX_ATTEMPTS, err, status,
                     (unsigned)(delay * portTICK_PERIOD_MS));
            vTaskDelay(delay);
        }

        if (err == ESP_OK && status == 200) {
            ESP_LOGI(TAG, "Push OK after %u attempt(s): %s", attempts, ctx->title);
        } else {
            ESP_LOGE(TAG, "Push failed after %u attempt(s): err=%d status=%d",
                     attempts, err, status);
        }

        /* Notify durable outbox users only after the terminal HTTP result.
         * The callback must run before this context is reused for the next
         * queued request. */
        if (ctx->result_cb) {
            ctx->result_cb(err == ESP_OK && status == 200, ctx->result_ctx);
        }

        /* Reuse this task and work buffer for the next queued notification.
         * This caps TLS memory to one push regardless of alarm bursts. */
        xSemaphoreTake(s_push_lock, portMAX_DELAY);
        if (!s_push_paused && s_pending_count > 0) {
            push_request_t *request = &s_pending[s_pending_head];
            memset(ctx->title, 0, sizeof(ctx->title));
            memset(ctx->content, 0, sizeof(ctx->content));
            strncpy(ctx->title, request->title, sizeof(ctx->title) - 1);
            strncpy(ctx->content, request->content, sizeof(ctx->content) - 1);
            ctx->result_cb = request->result_cb;
            ctx->result_ctx = request->result_ctx;
            s_pending_head = (s_pending_head + 1) % PUSH_PENDING_DEPTH;
            s_pending_count--;
            xSemaphoreGive(s_push_lock);
            continue;
        }
        s_push_active = false;
        xSemaphoreGive(s_push_lock);
        break;
    }

    free(ctx);
    vTaskDelete(NULL);
}

esp_err_t push_client_init(void)
{
    if (s_push_lock) return ESP_OK;
    s_push_lock = xSemaphoreCreateMutex();
    return s_push_lock ? ESP_OK : ESP_ERR_NO_MEM;
}

bool push_client_set_paused(bool paused)
{
    if (!s_push_lock && push_client_init() != ESP_OK) return false;
    xSemaphoreTake(s_push_lock, portMAX_DELAY);
    bool idle_before_change = !s_push_active;
    s_push_paused = paused;
    if (!paused) push_start_next_locked();
    xSemaphoreGive(s_push_lock);
    return idle_before_change;
}

bool push_client_is_busy(void)
{
    if (!s_push_lock) return false;
    xSemaphoreTake(s_push_lock, portMAX_DELAY);
    bool busy = s_push_active;
    xSemaphoreGive(s_push_lock);
    return busy;
}

bool push_client_is_busy_nonblocking(void)
{
    if (!s_push_lock) return false;
    if (xSemaphoreTake(s_push_lock, 0) != pdTRUE) {
        /* The wake-word audio loop must never block behind an HTTPS worker. */
        return true;
    }
    bool busy = s_push_active;
    xSemaphoreGive(s_push_lock);
    return busy;
}

void push_client_kick(void)
{
    if (!s_push_lock) return;
    xSemaphoreTake(s_push_lock, portMAX_DELAY);
    (void)push_start_next_locked();
    xSemaphoreGive(s_push_lock);
}

/* ── Public API：串行化推送；忙时保留两个待发送事件 ── */
bool push_alert_to_phone_with_result(const char *title, const char *content,
                                     push_result_cb_t cb, void *user_ctx)
{
    if (!s_push_lock && push_client_init() != ESP_OK) {
        ESP_LOGE(TAG, "Push state init failed");
        return false;
    }

    xSemaphoreTake(s_push_lock, portMAX_DELAY);
    if (s_pending_count >= PUSH_PENDING_DEPTH) {
        ESP_LOGW(TAG, "Push queue full; keep earlier high-value notifications");
        xSemaphoreGive(s_push_lock);
        return false;
    }

    unsigned tail = (s_pending_head + s_pending_count) % PUSH_PENDING_DEPTH;
    snprintf(s_pending[tail].title, sizeof(s_pending[tail].title), "%s",
             title ? title : "");
    snprintf(s_pending[tail].content, sizeof(s_pending[tail].content), "%s",
             content ? content : "");
    s_pending[tail].result_cb = cb;
    s_pending[tail].result_ctx = user_ctx;
    s_pending_count++;
    /* The request is accepted once copied into the bounded queue.  A worker
     * allocation failure leaves it there for the next resume/request retry. */
    push_start_next_locked();
    xSemaphoreGive(s_push_lock);
    return true;
}

bool push_alert_to_phone(const char *title, const char *content)
{
    return push_alert_to_phone_with_result(title, content, NULL, NULL);
}
