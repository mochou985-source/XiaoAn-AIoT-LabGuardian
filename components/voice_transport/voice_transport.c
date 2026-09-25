#include "voice_transport.h"
#include "voice_sse.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SSE_CAP (128 * 1024) /* bounded PCM base64 chunk, allocated in PSRAM */

static void log_transport_heap(const char *phase)
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA;
    ESP_LOGI("VoiceHTTP", "%s dma_free=%u dma_largest=%u psram_free=%u",
             phase, (unsigned)heap_caps_get_free_size(caps),
             (unsigned)heap_caps_get_largest_free_block(caps),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
typedef struct {
    voice_sse_fn_t on_data;
    voice_cancel_fn_t cancelled;
    void *user;
    esp_err_t error;
} dispatch_ctx_t;

static int on_event(const char *data, size_t len, void *arg)
{
    dispatch_ctx_t *d = arg;
    if (d->cancelled && d->cancelled(d->user)) {
        d->error = ESP_ERR_INVALID_STATE;
        return -1;
    }
    d->error = d->on_data(data, len, d->user);
    return d->error == ESP_OK ? 0 : -1;
}

esp_err_t voice_http_sse_post(const char *host, const char *path,
                            const char *api_key, const char *json,
                            voice_sse_fn_t on_data,
                            voice_cancel_fn_t cancelled, void *user)
{
    if (!host || !path || !api_key || !json || !on_data) return ESP_ERR_INVALID_ARG;
    if (cancelled && cancelled(user)) return ESP_ERR_INVALID_STATE;
    char *line = heap_caps_malloc(SSE_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *event = heap_caps_malloc(SSE_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!line || !event) { free(line); free(event); return ESP_ERR_NO_MEM; }
    dispatch_ctx_t dispatch = {on_data, cancelled, user, ESP_OK};
    voice_sse_parser_t parser;
    voice_sse_init(&parser, line, event, SSE_CAP, on_event, &dispatch);
    esp_http_client_config_t config = {
        .host = host, .path = path, .transport_type = HTTP_TRANSPORT_OVER_SSL,
        .method = HTTP_METHOD_POST, .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096, .buffer_size_tx = 4096,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_err_t ret = client ? ESP_OK : ESP_ERR_NO_MEM;
    if (!client) goto done;
    esp_http_client_set_header(client, "api-key", api_key);
    /* Both headers are supported by MiMo; Bearer also permits compatible text
     * endpoints without exposing keys or changing the existing configuration. */
    size_t auth_size = strlen(api_key) + 8;
    char *auth = malloc(auth_size);
    if (!auth) { ret = ESP_ERR_NO_MEM; goto cleanup; }
    snprintf(auth, auth_size, "Bearer %s", api_key);
    esp_http_client_set_header(client, "Authorization", auth);
    free(auth);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Accept", "text/event-stream");
    log_transport_heap("before_connect");
    ret = esp_http_client_open(client, (int)strlen(json));
    if (ret != ESP_OK) goto cleanup;
    size_t sent = 0, total = strlen(json);
    while (sent < total) {
        if (cancelled && cancelled(user)) { ret = ESP_ERR_INVALID_STATE; goto cleanup; }
        size_t remaining = total - sent;
        int n = esp_http_client_write(client, json + sent, remaining > 4096 ? 4096 : (int)remaining);
        if (n <= 0) { ret = ESP_FAIL; goto cleanup; }
        sent += (size_t)n;
    }
    if (cancelled && cancelled(user)) { ret = ESP_ERR_INVALID_STATE; goto cleanup; }
    if (esp_http_client_fetch_headers(client) < 0) { ret = ESP_FAIL; goto cleanup; }
    if (cancelled && cancelled(user)) { ret = ESP_ERR_INVALID_STATE; goto cleanup; }
    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        /* Never log a cloud error body: it can contain user speech or tokens. */
        ESP_LOGW("VoiceHTTP", "SSE request HTTP status=%d", status);
        ret = ESP_FAIL; goto cleanup;
    }
    log_transport_heap("stream_ready");
    esp_http_client_set_timeout_ms(client, 1000);
    int64_t last_data = esp_timer_get_time();
    int64_t started = last_data;
    char bytes[2048];
    while (!parser.done) {
        if (cancelled && cancelled(user)) { ret = ESP_ERR_INVALID_STATE; break; }
        if (esp_timer_get_time() - last_data > 20000000LL ||
            esp_timer_get_time() - started > 90000000LL) { ret = ESP_ERR_TIMEOUT; break; }
        int n = esp_http_client_read(client, bytes, sizeof(bytes));
        if (n > 0) {
            last_data = esp_timer_get_time();
            if (voice_sse_feed(&parser, bytes, (size_t)n)) {
                ret = dispatch.error != ESP_OK ? dispatch.error : ESP_ERR_INVALID_RESPONSE;
                break;
            }
        } else if (n == 0 && esp_http_client_is_complete_data_received(client)) {
            /* SSE [DONE] is required, otherwise a cut connection could play a
             * plausible partial answer and appear to have completed normally. */
            ret = parser.done ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
            break;
        } else if (n < 0 && n != -ESP_ERR_HTTP_EAGAIN) {
            ret = ESP_FAIL;
            break;
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    if (ret == ESP_OK && voice_sse_finish(&parser)) ret = ESP_ERR_INVALID_RESPONSE;
cleanup:
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
done:
    free(line); free(event);
    log_transport_heap("request_finished");
    return ret;
}
