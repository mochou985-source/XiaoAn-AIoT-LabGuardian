#include "cam_web.h"
#include "actuator_manager.h"
#include "llm_client.h"
#include "vision_manager.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "CamWeb";

static cam_web_status_cb_t s_status_cb = NULL;
static cam_web_risk_cb_t s_risk_cb = NULL;
static httpd_handle_t s_server = NULL;
static SemaphoreHandle_t s_patrol_lock = NULL;
static uint8_t *s_patrol_jpeg = NULL;
static size_t s_patrol_jpeg_len = 0;
static uint32_t s_patrol_jpeg_seq = 0;
static int64_t s_patrol_jpeg_ts_us = 0;
static char s_node_id[24] = {0};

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

void cam_web_set_status_cb(cam_web_status_cb_t cb)
{
    s_status_cb = cb;
}

void cam_web_set_risk_cb(cam_web_risk_cb_t cb)
{
    s_risk_cb = cb;
}

esp_err_t cam_web_update_patrol_jpeg(const uint8_t *jpeg, size_t len)
{
    if (!jpeg || len < 512) return ESP_ERR_INVALID_ARG;

    if (!s_patrol_lock) {
        s_patrol_lock = xSemaphoreCreateMutex();
        if (!s_patrol_lock) return ESP_ERR_NO_MEM;
    }

    uint8_t *copy = cam_web_alloc(len);
    if (!copy) return ESP_ERR_NO_MEM;
    memcpy(copy, jpeg, len);

    xSemaphoreTake(s_patrol_lock, portMAX_DELAY);
    free(s_patrol_jpeg);
    s_patrol_jpeg = copy;
    s_patrol_jpeg_len = len;
    s_patrol_jpeg_seq++;
    s_patrol_jpeg_ts_us = esp_timer_get_time();
    xSemaphoreGive(s_patrol_lock);

    ESP_LOGI(TAG, "K230 patrol image cached for web: seq=%u len=%u",
             (unsigned)s_patrol_jpeg_seq, (unsigned)len);
    return ESP_OK;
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

static esp_err_t color_status_handler(httpd_req_t *req)
{
    int r = 0, g = 0, b = 0, h = 0;
    vision_manager_get_color(&r, &g, &b, &h);

    char json[96];
    int n = snprintf(json, sizeof(json),
                     "{\"r\":%d,\"g\":%d,\"b\":%d,\"h\":%d}", r, g, b, h);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, n);
}

static esp_err_t control_handler(httpd_req_t *req)
{
    char q[128];
    int r = -1, g = -1, b = -1, h = -1;
    const size_t qlen = httpd_req_get_url_query_len(req) + 1;
    if (qlen > 1 && qlen <= sizeof(q) &&
        httpd_req_get_url_query_str(req, q, qlen) == ESP_OK) {
        char v[16];
        if (httpd_query_key_value(q, "r", v, sizeof(v)) == ESP_OK) r = atoi(v);
        if (httpd_query_key_value(q, "g", v, sizeof(v)) == ESP_OK) g = atoi(v);
        if (httpd_query_key_value(q, "b", v, sizeof(v)) == ESP_OK) b = atoi(v);
        if (httpd_query_key_value(q, "h", v, sizeof(v)) == ESP_OK) h = atoi(v);
    }
    vision_manager_set_color(r, g, b, h);
    return color_status_handler(req);
}

static esp_err_t patrol_image_handler(httpd_req_t *req)
{
    if (!s_patrol_lock) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no patrol image");
        return ESP_FAIL;
    }

    uint8_t *copy = NULL;
    size_t len = 0;
    uint32_t seq = 0;

    xSemaphoreTake(s_patrol_lock, portMAX_DELAY);
    if (s_patrol_jpeg && s_patrol_jpeg_len > 0) {
        len = s_patrol_jpeg_len;
        seq = s_patrol_jpeg_seq;
        copy = cam_web_alloc(len);
        if (copy) memcpy(copy, s_patrol_jpeg, len);
    }
    xSemaphoreGive(s_patrol_lock);

    if (!copy || len == 0) {
        free(copy);
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no patrol image");
        return ESP_FAIL;
    }

    char etag[24];
    snprintf(etag, sizeof(etag), "\"%u\"", (unsigned)seq);
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "ETag", etag);
    esp_err_t ret = httpd_resp_send(req, (const char *)copy, len);
    free(copy);
    return ret;
}

static esp_err_t api_status_handler(httpd_req_t *req)
{
    sensor_data_t s = {0};
    if (s_status_cb) {
        s_status_cb(&s);
    }

    cam_web_risk_status_t r = {0};
    r.scene_name = "Normal";
    if (s_risk_cb) {
        s_risk_cb(&r);
    }
    if (!r.scene_name) {
        r.scene_name = "";
    }
    const char *event1 = r.event1 ? r.event1 : "";
    const char *event2 = r.event2 ? r.event2 : "";
    const char *event3 = r.event3 ? r.event3 : "";
    const char *event4 = r.event4 ? r.event4 : "";
    const char *event5 = r.event5 ? r.event5 : "";

    /* Registered face names are user input.  Escape the two JSON metacharacters
     * and replace ASCII controls so a name cannot corrupt /api/status. */
    char identity_name[96] = {0};
    size_t identity_pos = 0;
    for (size_t i = 0; r.identity_name[i] && identity_pos + 2 < sizeof(identity_name); i++) {
        unsigned char ch = (unsigned char)r.identity_name[i];
        if (ch == '"' || ch == '\\') {
            identity_name[identity_pos++] = '\\';
            identity_name[identity_pos++] = (char)ch;
        } else if (ch < 0x20) {
            identity_name[identity_pos++] = ' ';
        } else {
            identity_name[identity_pos++] = (char)ch;
        }
    }
    identity_name[identity_pos] = '\0';

    uint32_t patrol_seq = 0;
    size_t patrol_len = 0;
    int patrol_age_ms = -1;
    if (s_patrol_lock) {
        xSemaphoreTake(s_patrol_lock, portMAX_DELAY);
        patrol_seq = s_patrol_jpeg_seq;
        patrol_len = s_patrol_jpeg_len;
        if (s_patrol_jpeg_ts_us > 0) {
            patrol_age_ms = (int)((esp_timer_get_time() - s_patrol_jpeg_ts_us) / 1000);
        }
        xSemaphoreGive(s_patrol_lock);
    }

    const char *node_id = cam_web_get_node_id();
    /* httpd has a deliberately modest task stack.  Formatting several floats
     * invokes newlib dtoa/vfprintf, so keeping this 2.9 KB response buffer on
     * that stack eventually trips stack protection under normal 2 s polling. */
    const size_t json_cap = 3072;
    char *json = cam_web_alloc(json_cap);
    if (!json) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_ERR_NO_MEM;
    }
    int n = snprintf(json, json_cap,
        "{"
        "\"node\":{\"id\":\"%s\",\"name\":\"%s\",\"location\":\"\"},"
        "\"temperature\":%.1f,"
        "\"humidity\":%.1f,"
        "\"co2_ppm\":%u,"
        "\"tvoc_ppb\":%u,"
        "\"smoke_raw\":%u,"
        "\"door_open\":%s,"
        "\"fan_on\":%s,"
        "\"buzzer_on\":%s,"
        "\"gas_alarm\":%s,"
        "\"smoke_alarm\":%s,"
        "\"temp_alarm\":%s,"
        "\"risk_fused\":%.3f,"
        "\"risk_load\":%.3f,"
        "\"risk_sensor\":%.3f,"
        "\"risk_baseline\":%.3f,"
        "\"risk_vision\":%.3f,"
        "\"baseline_ready\":%s,"
        "\"baseline\":{\"temp\":{\"mean\":%.2f,\"sigma\":%.2f,\"z\":%.2f},"
        "\"humidity\":{\"mean\":%.2f,\"sigma\":%.2f,\"z\":%.2f},"
        "\"co2\":{\"mean\":%.2f,\"sigma\":%.2f,\"z\":%.2f},"
        "\"smoke\":{\"mean\":%.2f,\"sigma\":%.2f,\"z\":%.2f},"
        "\"tvoc\":{\"mean\":%.2f,\"sigma\":%.2f,\"z\":%.2f}},"
        "\"scene_id\":%d,"
        "\"scene\":\"%s\","
        "\"briefing\":{\"patrols\":%d,\"vision_abnormal\":%d,\"sensor_alarms\":%d,"
        "\"access_granted\":%d,\"access_denied\":%d,"
        "\"events\":[\"%s\",\"%s\",\"%s\",\"%s\",\"%s\"]},"
        "\"identity_event\":{\"boot_id\":%u,\"seq\":%u,\"authorized\":%s,"
        "\"name\":\"%s\",\"confidence\":%.3f,\"age_ms\":%d},"
        "\"patrol_image\":{\"seq\":%u,\"len\":%u,\"age_ms\":%d,\"url\":\"/api/patrol.jpg\"}"
        "}",
        node_id,
        node_id,
        (double)s.temperature,
        (double)s.humidity,
        s.co2_ppm,
        s.tvoc_ppb,
        s.smoke_raw,
        actuator_door_is_open() ? "true" : "false",
        actuator_fan_is_on() ? "true" : "false",
        actuator_buzzer_is_on() ? "true" : "false",
        s.gas_alarm ? "true" : "false",
        s.smoke_alarm ? "true" : "false",
        s.temp_alarm ? "true" : "false",
        (double)r.fused_risk,
        (double)r.env_load,
        (double)r.sensor_risk,
        (double)r.baseline_risk,
        (double)r.vision_risk,
        r.baseline_ready ? "true" : "false",
        (double)r.temp_base,
        (double)r.temp_sigma,
        (double)r.temp_z,
        (double)r.humidity_base,
        (double)r.humidity_sigma,
        (double)r.humidity_z,
        (double)r.co2_base,
        (double)r.co2_sigma,
        (double)r.co2_z,
        (double)r.smoke_base,
        (double)r.smoke_sigma,
        (double)r.smoke_z,
        (double)r.tvoc_base,
        (double)r.tvoc_sigma,
        (double)r.tvoc_z,
        r.scene_id,
        r.scene_name,
        r.patrols,
        r.vision_abnormal,
        r.sensor_alarms,
        r.access_granted,
        r.access_denied,
        event1,
        event2,
        event3,
        event4,
        event5,
        (unsigned)r.identity_boot_id,
        (unsigned)r.identity_seq,
        r.identity_authorized ? "true" : "false",
        identity_name,
        (double)r.identity_confidence,
        r.identity_age_ms,
        (unsigned)patrol_seq,
        (unsigned)patrol_len,
        patrol_age_ms);

    if (n < 0 || n >= (int)json_cap) {
        ESP_LOGE(TAG, "Status JSON overflow: required=%d capacity=%u",
                 n, (unsigned)json_cap);
        free(json);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "status payload too large");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t send_ret = httpd_resp_send(req, json, n);
    free(json);
    return send_ret;
}

static esp_err_t api_action_handler(httpd_req_t *req)
{
    char q[96] = {0};
    char cmd[32] = {0};
    const size_t qlen = httpd_req_get_url_query_len(req) + 1;
    if (qlen <= 1 || qlen > sizeof(q) ||
        httpd_req_get_url_query_str(req, q, qlen) != ESP_OK ||
        httpd_query_key_value(q, "cmd", cmd, sizeof(cmd)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing cmd");
        return ESP_FAIL;
    }

    const char *msg = "ok";
    if (strcmp(cmd, "door_open") == 0) {
        actuator_door_open_then_close(0);
        msg = "door_open";
    } else if (strcmp(cmd, "door_close") == 0) {
        actuator_set_door(false);
        msg = "door_close";
    } else if (strcmp(cmd, "fan_on") == 0) {
        actuator_set_fan(100);
        msg = "fan_on";
    } else if (strcmp(cmd, "fan_off") == 0) {
        actuator_set_fan(0);
        msg = "fan_off";
    } else if (strcmp(cmd, "buzzer_on") == 0) {
        actuator_set_buzzer(true);
        msg = "buzzer_on";
    } else if (strcmp(cmd, "buzzer_off") == 0) {
        actuator_set_buzzer(false);
        msg = "buzzer_off";
    } else {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "unknown cmd");
        return ESP_FAIL;
    }

    char json[80];
    int n = snprintf(json, sizeof(json), "{\"ok\":true,\"action\":\"%s\"}", msg);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, json, n);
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
        { .uri = "/status", .method = HTTP_GET, .handler = color_status_handler },
        { .uri = "/control", .method = HTTP_GET, .handler = control_handler },
        { .uri = "/api/status", .method = HTTP_GET, .handler = api_status_handler },
        { .uri = "/api/action", .method = HTTP_GET, .handler = api_action_handler },
        { .uri = "/api/experiment/context", .method = HTTP_GET, .handler = api_experiment_context_handler },
        { .uri = "/api/experiment/context", .method = HTTP_POST, .handler = api_experiment_context_handler },
        { .uri = "/api/patrol.jpg", .method = HTTP_GET, .handler = patrol_image_handler },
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
