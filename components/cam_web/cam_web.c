#include "cam_web.h"
#include "llm_client.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "CamWeb";

static cam_web_product_json_cb_t s_product_json_cb = NULL;
static httpd_handle_t s_server = NULL;
static char s_node_id[24] = {0};
void cam_web_set_product_json_cb(cam_web_product_json_cb_t cb) { s_product_json_cb=cb; }
extern esp_err_t cam_web_notice_handler(httpd_req_t *req);

static const char *cam_web_get_node_id(void)
{
    if (s_node_id[0]) return s_node_id;
    uint8_t mac[6] = {0};
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        snprintf(s_node_id, sizeof(s_node_id), "P4-%02X%02X%02X%02X%02X%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        snprintf(s_node_id, sizeof(s_node_id), "P4-UNAVAILABLE");
    }
    return s_node_id;
}

/* ESP-IDF's target_add_binary_data() derives these names from the file
 * basename.  This intentionally works for both index.html fallback and
 * web_assets/index.html rich builds. */
extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[]   asm("_binary_index_html_end");

#if CAM_WEB_HAS_RICH_ASSETS
extern const uint8_t app_js_gz_start[] asm("_binary_app_js_gz_start");
extern const uint8_t app_js_gz_end[]   asm("_binary_app_js_gz_end");
extern const uint8_t app_css_gz_start[] asm("_binary_app_css_gz_start");
extern const uint8_t app_css_gz_end[]   asm("_binary_app_css_gz_end");
#endif

static void *cam_web_alloc(size_t len)
{
    void *p = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_malloc(len, MALLOC_CAP_8BIT);
    return p;
}

static esp_err_t index_handler(httpd_req_t *req)
{
    const char *start = index_html_start;
    const char *end = index_html_end;
    const size_t len = (size_t)(end - start);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, start, len);
}

#if CAM_WEB_HAS_RICH_ASSETS
static esp_err_t gzip_asset_handler(httpd_req_t *req)
{
    const uint8_t *start = NULL;
    const uint8_t *end = NULL;
    const char *content_type = NULL;

    if (strncmp(req->uri, "/app.js", 7) == 0 &&
        (req->uri[7] == '\0' || req->uri[7] == '?')) {
        start = app_js_gz_start;
        end = app_js_gz_end;
        content_type = "text/javascript; charset=utf-8";
    } else if (strncmp(req->uri, "/app.css", 8) == 0 &&
               (req->uri[8] == '\0' || req->uri[8] == '?')) {
        start = app_css_gz_start;
        end = app_css_gz_end;
        content_type = "text/css; charset=utf-8";
    } else {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "asset not found");
    }

    httpd_resp_set_type(req, content_type);
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Vary", "Accept-Encoding");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache, max-age=0");
    return httpd_resp_send(req, (const char *)start, (size_t)(end - start));
}
#endif

static esp_err_t api_status_handler(httpd_req_t *req)
{
    char *json = s_product_json_cb ? s_product_json_cb(cam_web_get_node_id()) : NULL;
    if (!json) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "status unavailable");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t ret = httpd_resp_sendstr(req, json);
    free(json);
    return ret;
}
static esp_err_t api_action_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "501 Not Implemented");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"use_p4_screen_confirmation\"}");
}

/* A bounded Web-to-voice bridge.  It only synchronizes the active teaching
 * session; it deliberately has no actuator, report-push, or cloud-AI path. */
static esp_err_t api_experiment_context_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET) {
        char *json = cam_web_alloc(1024);
        if (!json) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
            return ESP_ERR_NO_MEM;
        }
        json[0] = '\0';
        esp_err_t ret = llm_client_get_experiment_context_json(json, 1024);
        if (ret != ESP_OK) {
            free(json);
            /* ESP-IDF 5.5's httpd error enum has no 503 entry. */
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                "experiment context unavailable");
            return ret;
        }
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        esp_err_t send_ret = httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
        free(json);
        return send_ret;
    }

    if (req->method != HTTP_POST) {
        httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "method not allowed");
        return ESP_FAIL;
    }
    if (req->content_len <= 1 || req->content_len > 2048) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "experiment context must be 2..2048 bytes");
        return ESP_FAIL;
    }

    char *body = cam_web_alloc((size_t)req->content_len + 1U);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_ERR_NO_MEM;
    }
    int received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) {
            free(body);
            httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "request body timeout");
            return ESP_FAIL;
        }
        received += n;
    }
    body[received] = '\0';

    esp_err_t ret = llm_client_sync_experiment_context_json(body);
    free(body);
    if (ret != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid experiment context");
        return ret;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "{\"ok\":true,\"scope\":\"voice_experiment_context\"}");
}

static esp_err_t context_options_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t favicon_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t cam_web_start(void)
{
    if (s_server != NULL) {
        return ESP_OK;
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.ctrl_port = 32680;
    cfg.stack_size = 6144;
    cfg.lru_purge_enable = true;
    cfg.max_open_sockets = 6;
    cfg.max_uri_handlers = 14;
    cfg.recv_wait_timeout = 5;
    cfg.send_wait_timeout = 5;
    cfg.keep_alive_enable = false;

    esp_err_t ret = httpd_start(&s_server, &cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start(80) failed: %s", esp_err_to_name(ret));
        s_server = NULL;
        return ret;
    }

    const httpd_uri_t uris[] = {
        { .uri = "/", .method = HTTP_GET, .handler = index_handler },
        { .uri = "/index.html", .method = HTTP_GET, .handler = index_handler },
#if CAM_WEB_HAS_RICH_ASSETS
        { .uri = "/app.js", .method = HTTP_GET, .handler = gzip_asset_handler },
        { .uri = "/app.css", .method = HTTP_GET, .handler = gzip_asset_handler },
#endif
        { .uri = "/api/status", .method = HTTP_GET, .handler = api_status_handler },
        { .uri = "/api/action", .method = HTTP_GET, .handler = api_action_handler },
        { .uri = "/api/experiment/context", .method = HTTP_GET, .handler = api_experiment_context_handler },
        { .uri = "/api/experiment/context", .method = HTTP_POST, .handler = api_experiment_context_handler },
        { .uri = "/api/experiment/context", .method = HTTP_OPTIONS, .handler = context_options_handler },
        { .uri = "/api/vision/notice", .method = HTTP_POST, .handler = cam_web_notice_handler },
        { .uri = "/favicon.ico", .method = HTTP_GET, .handler = favicon_handler },
    };

    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_server, &uris[i]);
    }

    ESP_LOGI(TAG, "Web console started: http://<P4-IP>/ (LAN data/control only)");
    return ESP_OK;
}

void cam_web_stop(void)
{
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
}
