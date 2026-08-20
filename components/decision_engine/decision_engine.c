/* ================================================================
 * decision_engine.c — 中央决策引擎实现
 * ----------------------------------------------------------------
 * - EventGroup 承载布尔事件位（气体/烟雾/视觉/语音/MQTT 命令…）
 * - Queue   承载 MQTT 下行 decision_cmd_t 序列
 * - Mutex   保护字符串缓冲（视觉描述、语音文字）
 * - Flag    s_report_pending 由轮询消费（main.c 的 decision_task）
 *
 * decision_engine_run() 是事件循环主体，在 decision_task 中被反复
 * 调用，最多阻塞 2 s 后超时返回，便于上层周期性轮询其它逻辑。
 * ================================================================ */

#include "decision_engine.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "sensor_manager.h"
#include "actuator_manager.h"

static const char *TAG = "Decision";

/* ── 同步原语 ───────────────────────────────────────────────────── */
static EventGroupHandle_t s_evt_group;
static QueueHandle_t      s_cmd_queue;
static SemaphoreHandle_t  s_str_mutex;

/* ── 内部状态机（单线程消费，无需锁） ────────────────────────────── */
static bool s_gas_active     = false;
static bool s_smoke_active   = false;
static bool s_person_present = false;
static bool s_report_pending = false;

/* ── 字符串缓冲（s_str_mutex 保护） ────────────────────────────── */
static char s_vision_alert_buf[256];
static char s_voice_cmd_buf[256];

/* ──────────────────────────────────────────────────────────────────
 * 联动处理函数（仅由 decision_engine_run 内部调用）
 * 这里只做"立刻能见效"的硬件动作；耗时的 LLM 推理由 main.c 协调。
 * ────────────────────────────────────────────────────────────────── */

/* 有害气体超标：通风 + 蜂鸣 + 红灯 + 在场则语音播报 */
static void handle_gas_alarm(void)
{
    ESP_LOGW(TAG, "GAS ALARM: buzzer");
    actuator_set_buzzer(true);
    if (s_person_present) actuator_trigger_voice_alert();
}

/* 气体警报解除：恢复绿灯安全状态 */
static void handle_gas_clear(void)
{
    ESP_LOGI(TAG, "Gas alarm cleared");
    actuator_set_buzzer(false);
}

/* 烟雾报警：与气体类似但强制语音播报 */
static void handle_smoke_alarm(void)
{
    ESP_LOGW(TAG, "SMOKE ALARM: buzzer");
    actuator_set_buzzer(true);
    actuator_trigger_voice_alert();
}

/* 陌生人脸：蜂鸣 + 红灯（不开通风） */
static void handle_unauthorized_face(const char *name)
{
    ESP_LOGW(TAG, "Unauthorized person: %s", name ? name : "unknown");
    actuator_set_buzzer(true);
}

/* 已授权人脸：开门 3 s 后自动锁回 */
static void handle_authorized_face(const char *name)
{
    ESP_LOGI(TAG, "Authorized: %s — opening door", name ? name : "unknown");
    actuator_door_open_then_close(0);   /* 0 = 用 CFG_ACT_SERVO_OPEN_MS */
}

/* 视觉违规：短鸣 0.5 s + 红灯保留（强度低于气体报警） */
static void handle_vision_alert(const char *desc)
{
    ESP_LOGW(TAG, "VISION ALERT: %s", desc ? desc : "");
    actuator_set_buzzer(true);
    vTaskDelay(pdMS_TO_TICKS(500));
    actuator_set_buzzer(false);
}

/* 语音指令：硬件侧只记录；具体执行由 main.c on_asr_result 完成 */
static void handle_voice_cmd(const char *text)
{
    ESP_LOGI(TAG, "Voice command received: %s", text ? text : "");
}

/* MQTT 下行控制：直接映射到执行器接口 */
static void handle_mqtt_cmd(decision_cmd_t cmd)
{
    switch (cmd) {
        case CMD_BUZZER_ON:            actuator_set_buzzer(true);           break;
        case CMD_BUZZER_OFF:           actuator_set_buzzer(false);          break;
        case CMD_DOOR_OPEN:            actuator_door_open_then_close(0);    break;
        case CMD_DOOR_CLOSE:           actuator_set_door(false);            break;
        case CMD_GENERATE_REPORT:
            s_report_pending = true;
            break;
        case CMD_REQUEST_LLM_ANALYSIS:
            /* 由 main.c 的 decision_task 检查 sensor_is_alarm() 触发 */
            xEventGroupSetBits(s_evt_group, EVT_LLM_RESPONSE_READY);
            break;
        default: break;
    }
}

/* ──────────────────────────────────────────────────────────────────
 * Public API
 * ────────────────────────────────────────────────────────────────── */

/* 创建 EventGroup / Queue / Mutex，清空缓冲 */
esp_err_t decision_engine_init(void)
{
    s_evt_group  = xEventGroupCreate();
    s_cmd_queue  = xQueueCreate(8, sizeof(decision_cmd_t));
    s_str_mutex  = xSemaphoreCreateMutex();
    memset(s_vision_alert_buf, 0, sizeof(s_vision_alert_buf));
    memset(s_voice_cmd_buf,    0, sizeof(s_voice_cmd_buf));
    ESP_LOGI(TAG, "Decision engine initialized");
    return ESP_OK;
}

EventGroupHandle_t decision_engine_get_event_group(void)
{
    return s_evt_group;
}

/* ── 事件发布（线程安全：FreeRTOS 原语自身已加锁） ──────────────── */

void decision_engine_post_gas_alarm(bool active)
{
    if (active) xEventGroupSetBits  (s_evt_group, EVT_GAS_ALARM);
    else        xEventGroupClearBits(s_evt_group, EVT_GAS_ALARM);
}

void decision_engine_post_smoke_alarm(bool active)
{
    if (active) xEventGroupSetBits  (s_evt_group, EVT_SMOKE_ALARM);
    else        xEventGroupClearBits(s_evt_group, EVT_SMOKE_ALARM);
}

void decision_engine_post_door_event(bool open)
{
    if (open) xEventGroupSetBits  (s_evt_group, EVT_DOOR_OPENED);
    else      xEventGroupClearBits(s_evt_group, EVT_DOOR_OPENED);
}

/* 人脸事件：authorized 互斥设置；handle_* 立即执行硬件反应 */
void decision_engine_post_face_event(bool authorized, const char *name)
{
    if (authorized) {
        xEventGroupSetBits  (s_evt_group, EVT_FACE_AUTHORIZED);
        xEventGroupClearBits(s_evt_group, EVT_FACE_UNAUTHORIZED);
        s_person_present = true;
        handle_authorized_face(name);
    } else {
        xEventGroupSetBits  (s_evt_group, EVT_FACE_UNAUTHORIZED);
        xEventGroupClearBits(s_evt_group, EVT_FACE_AUTHORIZED);
        handle_unauthorized_face(name);
    }
}

/* 视觉违规描述：拷贝到内部缓冲后置位事件 */
void decision_engine_post_vision_alert(const char *description)
{
    if (!description) return;
    if (xSemaphoreTake(s_str_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        strncpy(s_vision_alert_buf, description, sizeof(s_vision_alert_buf) - 1);
        xSemaphoreGive(s_str_mutex);
    }
    xEventGroupSetBits(s_evt_group, EVT_VISION_ALERT);
}

/* 语音 ASR 文字：拷贝到缓冲后置位事件 */
void decision_engine_post_voice_cmd(const char *recognized_text)
{
    if (!recognized_text) return;
    if (xSemaphoreTake(s_str_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        strncpy(s_voice_cmd_buf, recognized_text, sizeof(s_voice_cmd_buf) - 1);
        xSemaphoreGive(s_str_mutex);
    }
    xEventGroupSetBits(s_evt_group, EVT_VOICE_COMMAND);
}

/* 日报请求：仅置标志，由 decision_task 异步处理 */
void decision_engine_post_report_request(void)
{
    s_report_pending = true;
    xEventGroupSetBits(s_evt_group, EVT_REPORT_REQUEST);
}

/* MQTT 下行命令：先入队，再置事件位 */
void decision_engine_post_mqtt_cmd(decision_cmd_t cmd)
{
    xQueueSend(s_cmd_queue, &cmd, 0);
    xEventGroupSetBits(s_evt_group, EVT_MQTT_CMD);
}

/* 消费报告请求标志（main.c decision_task 周期轮询） */
bool decision_engine_consume_report_request(void)
{
    if (s_report_pending) {
        s_report_pending = false;
        xEventGroupClearBits(s_evt_group, EVT_REPORT_REQUEST);
        return true;
    }
    return false;
}

/* ──────────────────────────────────────────────────────────────────
 * decision_engine_run — 事件循环主体
 * 等待感兴趣的事件位，最多阻塞 2 s；按位检查并触发硬件联动。
 * ────────────────────────────────────────────────────────────────── */
void decision_engine_run(void)
{
    /* 只等待边沿事件（触发后会被清除的位）。
     * EVT_GAS_ALARM / EVT_SMOKE_ALARM 是持久位：alarm 期间始终为 1，
     * 若放入等待掩码会使 xEventGroupWaitBits 立即返回、形成紧死循环。
     * 改为超时后通过 xEventGroupGetBits 单独读取持久位。 */
    EventBits_t bits = xEventGroupWaitBits(
        s_evt_group,
        EVT_MQTT_CMD | EVT_VISION_ALERT | EVT_VOICE_COMMAND,
        pdFALSE,        /* 不自动清除 */
        pdFALSE,        /* OR：任一位即返回 */
        pdMS_TO_TICKS(2000)
    );

    /* 合并持久报警位（不管是否超时都要检查） */
    bits |= xEventGroupGetBits(s_evt_group);

    /* 有害气体：上升沿触发，下降沿清除 */
    if (bits & EVT_GAS_ALARM) {
        if (!s_gas_active) { s_gas_active = true; handle_gas_alarm(); }
    } else {
        if (s_gas_active)  { s_gas_active = false; handle_gas_clear(); }
    }

    /* 烟雾：仅上升沿告警，避免重复鸣笛 */
    if ((bits & EVT_SMOKE_ALARM) && !s_smoke_active) {
        s_smoke_active = true;
        handle_smoke_alarm();
    } else if (!(bits & EVT_SMOKE_ALARM)) {
        s_smoke_active = false;
    }

    /* 视觉违规：每次都触发短鸣，处理后清位 */
    if (bits & EVT_VISION_ALERT) {
        char desc[256] = {0};
        if (xSemaphoreTake(s_str_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            strncpy(desc, s_vision_alert_buf, sizeof(desc) - 1);
            xSemaphoreGive(s_str_mutex);
        }
        handle_vision_alert(desc);
        xEventGroupClearBits(s_evt_group, EVT_VISION_ALERT);
    }

    /* 语音指令：处理后清位 */
    if (bits & EVT_VOICE_COMMAND) {
        char text[256] = {0};
        if (xSemaphoreTake(s_str_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            strncpy(text, s_voice_cmd_buf, sizeof(text) - 1);
            xSemaphoreGive(s_str_mutex);
        }
        handle_voice_cmd(text);
        xEventGroupClearBits(s_evt_group, EVT_VOICE_COMMAND);
    }

    /* MQTT 下行：将队列里所有命令依次执行 */
    if (bits & EVT_MQTT_CMD) {
        decision_cmd_t cmd;
        while (xQueueReceive(s_cmd_queue, &cmd, 0) == pdTRUE) {
            handle_mqtt_cmd(cmd);
        }
        xEventGroupClearBits(s_evt_group, EVT_MQTT_CMD);
    }
}
