/* ================================================================
 * comm_manager.c — WiFi + MQTT 客户端实现
 * ----------------------------------------------------------------
 * 启动顺序：
 *   1. wifi_init_sta()   阻塞最长 15 s 等待 GOT_IP
 *   2. esp_mqtt_client_init/start
 *   3. MQTT_EVENT_CONNECTED 后订阅 CFG_TOPIC_CMD
 *
 * 上报由 comm_manager_tick() 周期推送传感器快照；其它消息（人脸、
 * LLM、视觉、语音、日报）由各业务任务在事件触发时主动调用。
 * ================================================================ */

#include "comm_manager.h"

#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "mqtt_client.h"
#include "cJSON.h"
#include "project_config.h"

static const char *TAG = "CommMgr";

#define WIFI_CONNECTED_BIT  BIT0

static EventGroupHandle_t       s_wifi_evt;
static esp_mqtt_client_handle_t s_mqtt;
static bool                     s_mqtt_connected = false;
static bool                     s_mqtt_started   = false;
static bool                     s_mqtt_paused    = false;
static int                      s_retry_num      = 0;
static bool                     s_ever_connected = false;
/* MQTT may be deliberately paused while a TLS-heavy VLM request is running;
 * keep the physical Wi-Fi link state separate from that service state. */
static bool                     s_wifi_connected = false;
static char                     s_ip_str[16]     = {0};

/* 用户注册的 MQTT 下行命令回调（topic + payload + len） */
static void (*s_cmd_cb)(const char *topic, const char *payload, int len) = NULL;

/* 用户注册的传感器数据回调（payload + len） */
static comm_sensor_cb_t s_sensor_cb = NULL;

/* 前向声明 */
static void mqtt_event_handler(void *arg, esp_event_base_t base,
                                int32_t id, void *data);

/* ──────────────────────────────────────────────────────────────────
 * mqtt_start_if_needed — 只启动一次 MQTT 客户端（幂等）
 * ────────────────────────────────────────────────────────────────── */
static void mqtt_start_if_needed(void)
{
    if (s_mqtt_paused) return;
    if (s_mqtt_started) return;
    s_mqtt_started = true;

    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = CFG_MQTT_BROKER_URI,
        .credentials = {
            .client_id = CFG_MQTT_CLIENT_ID,
            .username  = CFG_MQTT_USERNAME,
            .authentication.password = CFG_MQTT_PASSWORD_STR,
        },
        .buffer.size = 1024,
    };
    s_mqtt = esp_mqtt_client_init(&mqtt_cfg);
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(
        s_mqtt, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL));
    ESP_ERROR_CHECK(esp_mqtt_client_start(s_mqtt));
    ESP_LOGI(TAG, "MQTT client started");
}

void comm_manager_pause_mqtt(void)
{
    if (!s_mqtt_started || !s_mqtt || s_mqtt_paused) return;
    s_mqtt_paused = true;
    s_mqtt_connected = false;
    esp_err_t ret = esp_mqtt_client_stop(s_mqtt);
    ESP_LOGI(TAG, "MQTT paused for high-memory network task (%s)", esp_err_to_name(ret));
}

void comm_manager_resume_mqtt(void)
{
    if (!s_mqtt_started || !s_mqtt || !s_mqtt_paused) return;
    s_mqtt_paused = false;
    esp_err_t ret = esp_mqtt_client_start(s_mqtt);
    ESP_LOGI(TAG, "MQTT resumed after high-memory network task (%s)", esp_err_to_name(ret));
}

/* ──────────────────────────────────────────────────────────────────
 * wifi_event_handler — 处理 WiFi/IP 事件
 * 永久重试：无论初次还是断线，都持续尝试直到连接成功。
 * GOT_IP 时自动启动 MQTT（若尚未启动）。
 * ────────────────────────────────────────────────────────────────── */
static void wifi_event_handler(void *arg, esp_event_base_t base,
                                int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        /* 无限重试，不论是首次还是断线后重连 */
        esp_wifi_connect();
        s_retry_num++;
        ESP_LOGW(TAG, "WiFi disconnected, retry #%d...", s_retry_num);
        s_wifi_connected = false;
        s_mqtt_connected = false;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&ev->ip_info.ip));
        ESP_LOGI(TAG, "Got IP: %s", s_ip_str);
        s_retry_num = 0;
        s_ever_connected = true;
        s_wifi_connected = true;
        xEventGroupSetBits(s_wifi_evt, WIFI_CONNECTED_BIT);
        /* WiFi 就绪 → 启动 MQTT（首次连接或断网后恢复都走这里） */
        mqtt_start_if_needed();
    }
}

/* ──────────────────────────────────────────────────────────────────
 * wifi_init_sta — STA 模式连接，阻塞直到拿到 IP 或重试用尽
 * ────────────────────────────────────────────────────────────────── */
static esp_err_t wifi_init_sta(void)
{
    esp_err_t ret;

    s_wifi_evt = xEventGroupCreate();
    if (!s_wifi_evt) return ESP_ERR_NO_MEM;

    ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) return ret;
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ret = esp_wifi_init(&cfg);
    if (ret != ESP_OK) { ESP_LOGE(TAG, "wifi_init failed: %s", esp_err_to_name(ret)); return ret; }

    esp_event_handler_instance_t inst_any, inst_got_ip;
    ret = esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, &inst_any);
    if (ret != ESP_OK) { ESP_LOGE(TAG, "wifi event reg failed: %s", esp_err_to_name(ret)); return ret; }
    ret = esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, &inst_got_ip);
    if (ret != ESP_OK) { ESP_LOGE(TAG, "ip event reg failed: %s", esp_err_to_name(ret)); return ret; }

    wifi_config_t wifi_cfg = {
        .sta = {
            .ssid     = CFG_WIFI_SSID,
            .password = CFG_WIFI_PASSWORD,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    ret = esp_wifi_set_mode(WIFI_MODE_STA);
    if (ret != ESP_OK) { ESP_LOGE(TAG, "set mode failed: %s", esp_err_to_name(ret)); return ret; }
    ret = esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
    if (ret != ESP_OK) { ESP_LOGE(TAG, "set config failed: %s", esp_err_to_name(ret)); return ret; }
    ret = esp_wifi_start();
    if (ret != ESP_OK) { ESP_LOGE(TAG, "wifi start failed: %s", esp_err_to_name(ret)); return ret; }

    EventBits_t bits = xEventGroupWaitBits(s_wifi_evt,
        WIFI_CONNECTED_BIT, pdFALSE, pdFALSE,
        pdMS_TO_TICKS(15000));

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "WiFi connected to SSID: %s", CFG_WIFI_SSID);
        esp_wifi_set_ps(WIFI_PS_NONE);
        return ESP_OK;
    }
    /* 15s 内未连上，但 WiFi 驱动仍在后台不断重试 */
    ESP_LOGW(TAG, "WiFi not connected in 15s, continuing in background...");
    return ESP_ERR_TIMEOUT;
}

/* ──────────────────────────────────────────────────────────────────
 * mqtt_event_handler — MQTT 客户端事件回调
 * CONNECTED 时订阅命令 topic；DATA 时把 payload 拷贝出来回调上层。
 * ────────────────────────────────────────────────────────────────── */
static void mqtt_event_handler(void *arg, esp_event_base_t base,
                                int32_t id, void *data)
{
    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)data;

    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        s_mqtt_connected = true;
        ESP_LOGI(TAG, "MQTT connected");
        esp_mqtt_client_subscribe(s_mqtt, CFG_TOPIC_CMD, 1);
        esp_mqtt_client_subscribe(s_mqtt, CFG_TOPIC_SENSOR, 1);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_mqtt_connected = false;
        ESP_LOGW(TAG, "MQTT disconnected");
        break;
    case MQTT_EVENT_DATA:
        ESP_LOGI(TAG, "MQTT RX topic=%.*s", ev->topic_len, ev->topic);
        {
            char topic[128] = {0}, payload[512] = {0};
            int tlen = ev->topic_len < (int)sizeof(topic)   - 1
                     ? ev->topic_len : (int)sizeof(topic)   - 1;
            int dlen = ev->data_len  < (int)sizeof(payload) - 1
                     ? ev->data_len  : (int)sizeof(payload) - 1;
            memcpy(topic,   ev->topic, tlen);
            memcpy(payload, ev->data,  dlen);

            /* 按 topic 路由：传感器 → sensor_cb，其余 → cmd_cb */
            if (strcmp(topic, CFG_TOPIC_SENSOR) == 0 && s_sensor_cb) {
                s_sensor_cb(payload, ev->data_len);
            } else if (s_cmd_cb) {
                s_cmd_cb(topic, payload, ev->data_len);
            }
        }
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "MQTT error");
        break;
    default:
        break;
    }
}

/* ══════════════════════════════════════════════════════════════════
 * Public API
 * ══════════════════════════════════════════════════════════════════ */

/* 初始化：启动 WiFi 并等待最多 15s。
 * 若 15s 内拿到 IP → MQTT 已由 GOT_IP 事件启动，返回 ESP_OK。
 * 若 15s 超时 → WiFi 持续后台重试，拿到 IP 时自动启动 MQTT，返回 ESP_ERR_TIMEOUT。
 * 调用方根据返回值决定是否立即做 SNTP 等操作，但系统始终持续连接。 */
esp_err_t comm_manager_init(void)
{
    esp_err_t ret = wifi_init_sta();
    ESP_LOGI(TAG, "Comm manager initialized (wifi=%s)",
             ret == ESP_OK ? "connected" : "connecting...");
    return ret;
}

void comm_manager_register_cmd_callback(
    void (*cb)(const char *topic, const char *payload, int len))
{
    s_cmd_cb = cb;
}

void comm_manager_register_sensor_callback(comm_sensor_cb_t cb)
{
    s_sensor_cb = cb;
}

bool comm_manager_is_wifi_connected(void)
{
    return s_wifi_connected;
}

bool comm_manager_is_connected(void)
{
    return s_mqtt_connected;
}

/* ──────────────────────────────────────────────────────────────────
 * publish_*  系列
 * 各发布函数遵循同一模式：构建 cJSON → Print → publish → free。
 * 未连接时立即返回 ESP_ERR_INVALID_STATE，不会阻塞调用方。
 * ────────────────────────────────────────────────────────────────── */

esp_err_t comm_manager_publish_sensor(const sensor_data_t *data)
{
    if (!s_mqtt_connected || !data) return ESP_ERR_INVALID_STATE;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "temperature", data->temperature);
    cJSON_AddNumberToObject(root, "humidity",    data->humidity);
    cJSON_AddNumberToObject(root, "co2_ppm",     data->co2_ppm);
    cJSON_AddNumberToObject(root, "tvoc_ppb",    data->tvoc_ppb);
    cJSON_AddNumberToObject(root, "smoke_raw",   data->smoke_raw);
    cJSON_AddBoolToObject  (root, "door_open",   data->door_open);
    cJSON_AddBoolToObject  (root, "gas_alarm",   data->gas_alarm);
    cJSON_AddBoolToObject  (root, "smoke_alarm", data->smoke_alarm);
    cJSON_AddNumberToObject(root, "ts_ms",       (double)data->timestamp_ms);

    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return ESP_ERR_NO_MEM;

    int msg_id = esp_mqtt_client_publish(s_mqtt, CFG_TOPIC_SENSOR,
                                          json_str, 0, 1, 0);
    free(json_str);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t comm_manager_publish_alarm(const char *type, const char *detail)
{
    if (!s_mqtt_connected) return ESP_ERR_INVALID_STATE;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type",   type   ? type   : "");
    cJSON_AddStringToObject(root, "detail", detail ? detail : "");

    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return ESP_ERR_NO_MEM;

    int msg_id = esp_mqtt_client_publish(s_mqtt, CFG_TOPIC_ALARM,
                                          json_str, 0, 1, 0);
    free(json_str);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t comm_manager_publish_face(bool authorized, const char *name,
                                     const uint8_t *jpeg, size_t len)
{
    if (!s_mqtt_connected) return ESP_ERR_INVALID_STATE;

    /* 当前只发元数据；JPEG 上传应改走对象存储或 base64 over MQTT */
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject  (root, "authorized", authorized);
    cJSON_AddStringToObject(root, "name",       name ? name : "unknown");
    cJSON_AddNumberToObject(root, "jpeg_bytes", (double)len);

    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return ESP_ERR_NO_MEM;

    int msg_id = esp_mqtt_client_publish(s_mqtt, CFG_TOPIC_FACE,
                                          json_str, 0, 1, 0);
    free(json_str);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t comm_manager_publish_llm(const char *suggestion)
{
    if (!s_mqtt_connected || !suggestion) return ESP_ERR_INVALID_STATE;
    int msg_id = esp_mqtt_client_publish(s_mqtt, CFG_TOPIC_LLM,
                                          suggestion, 0, 1, 0);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t comm_manager_publish_vision_alert(const char *description)
{
    if (!s_mqtt_connected || !description) return ESP_ERR_INVALID_STATE;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "description", description);
    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return ESP_ERR_NO_MEM;

    int msg_id = esp_mqtt_client_publish(s_mqtt, CFG_TOPIC_VISION,
                                          json_str, 0, 1, 0);
    free(json_str);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t comm_manager_publish_voice(const char *asr_text, const char *response)
{
    if (!s_mqtt_connected) return ESP_ERR_INVALID_STATE;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "asr",      asr_text ? asr_text : "");
    cJSON_AddStringToObject(root, "response", response ? response : "");
    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return ESP_ERR_NO_MEM;

    int msg_id = esp_mqtt_client_publish(s_mqtt, CFG_TOPIC_VOICE,
                                          json_str, 0, 1, 0);
    free(json_str);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t comm_manager_publish_report(const char *report)
{
    if (!s_mqtt_connected || !report) return ESP_ERR_INVALID_STATE;
    /* retain=1 方便新设备接入立刻看到当日报告 */
    int msg_id = esp_mqtt_client_publish(s_mqtt, CFG_TOPIC_REPORT,
                                          report, 0, 1, 1);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t comm_manager_publish_raw(const char *topic, const char *payload)
{
    if (!s_mqtt_connected || !topic || !payload) return ESP_ERR_INVALID_STATE;
    int msg_id = esp_mqtt_client_publish(s_mqtt, topic, payload, 0, 1, 0);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

/* ──────────────────────────────────────────────────────────────────
 * comm_manager_tick — 周期性上报传感器 + 报警
 * 由 comm_task 每 5 s 调用一次。
 * ────────────────────────────────────────────────────────────────── */
void comm_manager_tick(void)
{
    /* 传感器数据由 main.c 的 publish_telemetry() 统一上报，此处不重复发布 */
}

const char *comm_manager_get_ip(void)
{
    return s_ip_str[0] ? s_ip_str : NULL;
}
