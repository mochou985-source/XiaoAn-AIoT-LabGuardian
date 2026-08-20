#pragma once

/* ================================================================
 * comm_manager — WiFi + MQTT 通信
 * ----------------------------------------------------------------
 * - WiFi 站点模式连接（ESP32-P4 通过 hosted WiFi 协处理器）
 * - MQTT 发布订阅：
 *     上行：sensor / alarm / face / llm / vision / voice / report
 *     下行：cmd（控制指令）
 * - cmd 回调以 (topic, payload, len) 形式上报，业务层再解析 JSON。
 *
 * 凭证 / Topic 定义见 project_config.h 的 CFG_WIFI_* 与 CFG_TOPIC_*。
 * ================================================================ */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "sensor_manager.h"
#include "project_config.h"

/* 初始化：启动 WiFi 并等待最多 15s。
 * 返回 ESP_OK = 已连接并启动 MQTT；ESP_ERR_TIMEOUT = 后台持续重试。 */
esp_err_t comm_manager_init(void);

/* 由 comm_task 周期调用：上报最新传感器快照与报警 */
void      comm_manager_tick(void);

/* WiFi 当前是否已获取到 IP；暂停 MQTT 不会改变此状态。 */
bool      comm_manager_is_wifi_connected(void);

/* MQTT 是否已连接（断网时各 publish 会立刻失败） */
bool      comm_manager_is_connected(void);
void      comm_manager_pause_mqtt(void);
void      comm_manager_resume_mqtt(void);

/* 获取当前 STA IP（点分十进制字符串），未获取到则返回 NULL */
const char *comm_manager_get_ip(void);

/* 注册下行命令回调（订阅 CFG_TOPIC_CMD 后触发） */
void      comm_manager_register_cmd_callback(
              void (*cb)(const char *topic, const char *payload, int len));

/* 注册传感器数据回调（订阅 CFG_TOPIC_SENSOR 后触发，payload 已 null-terminated） */
typedef void (*comm_sensor_cb_t)(const char *payload, int len);
void      comm_manager_register_sensor_callback(comm_sensor_cb_t cb);

/* ── 上行发布接口 ───────────────────────────────────────────────── */
esp_err_t comm_manager_publish_sensor(const sensor_data_t *data);
esp_err_t comm_manager_publish_alarm(const char *type, const char *detail);
esp_err_t comm_manager_publish_face(bool authorized, const char *name,
                                     const uint8_t *jpeg, size_t len);
esp_err_t comm_manager_publish_llm(const char *suggestion);
esp_err_t comm_manager_publish_vision_alert(const char *description);
esp_err_t comm_manager_publish_voice(const char *asr_text, const char *response);
esp_err_t comm_manager_publish_report(const char *report);

/* 原始发布：直接往指定 topic 发 payload（用于测试/调试） */
esp_err_t comm_manager_publish_raw(const char *topic, const char *payload);
