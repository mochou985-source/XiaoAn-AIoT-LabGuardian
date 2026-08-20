#pragma once

/* ================================================================
 * decision_engine — 中央决策引擎
 * ----------------------------------------------------------------
 * 设计模式：EventGroup + Queue
 *   - 各业务任务（sensor / vision / audio / comm）通过
 *     decision_engine_post_xxx() 发布事件。
 *   - decision_task 调用 decision_engine_run() 阻塞等待事件位，
 *     收到事件后执行对应硬件联动（继电器/蜂鸣器/LED）。
 *   - 复杂逻辑（LLM 分析、TTS 播报、上报 MQTT）由 main.c 协调，
 *     decision_engine 只负责本地硬件即时反应。
 * ================================================================ */

#include <stdbool.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

/* ── EventGroup 事件位定义 ──────────────────────────────────────── */
#define EVT_GAS_ALARM           BIT0   /* CO₂ / TVOC 超标         */
#define EVT_SMOKE_ALARM         BIT1   /* 烟雾超标                */
#define EVT_DOOR_OPENED         BIT2   /* 门被打开                */
#define EVT_FACE_AUTHORIZED     BIT3   /* 已授权人员通过人脸识别  */
#define EVT_FACE_UNAUTHORIZED   BIT4   /* 检测到陌生人            */
#define EVT_MQTT_CMD            BIT5   /* 云端下发指令            */
#define EVT_LLM_RESPONSE_READY  BIT6   /* LLM 异步回调完成        */
#define EVT_VISION_ALERT        BIT7   /* VLM 检测到违规/危险     */
#define EVT_VOICE_COMMAND       BIT8   /* ASR 识别到语音指令      */
#define EVT_REPORT_REQUEST      BIT9   /* 请求生成日报            */

/* ── 控制指令枚举（MQTT 下行 / 语音意图共用） ───────────────────── */
typedef enum {
    CMD_NONE = 0,
    CMD_BUZZER_ON,
    CMD_BUZZER_OFF,
    CMD_DOOR_OPEN,           /* 开门（舵机转 90°，3s 后自动锁回） */
    CMD_DOOR_CLOSE,          /* 立即锁门 */
    CMD_REQUEST_LLM_ANALYSIS,
    CMD_SPEAK,               /* 语音播报指定文字   */
    CMD_GENERATE_REPORT,     /* 生成今日日报       */
} decision_cmd_t;

/* ── 生命周期 ───────────────────────────────────────────────────── */
esp_err_t decision_engine_init(void);

/* 由 decision_task 在循环中调用：阻塞等待事件并执行联动（最长 2 s 超时） */
void      decision_engine_run(void);

/* ── 事件发布（由对应业务任务调用） ─────────────────────────────── */
void      decision_engine_post_gas_alarm(bool active);
void      decision_engine_post_smoke_alarm(bool active);
void      decision_engine_post_door_event(bool open);
void      decision_engine_post_face_event(bool authorized, const char *name);
void      decision_engine_post_vision_alert(const char *description);
void      decision_engine_post_voice_cmd(const char *recognized_text);
void      decision_engine_post_report_request(void);
void      decision_engine_post_mqtt_cmd(decision_cmd_t cmd);

/* ── 标志消费（用于把异步请求传给 main.c 的高层逻辑） ───────────── */
/* 若有 pending 报告请求则返回 true 并清除标志 */
bool      decision_engine_consume_report_request(void);

/* 暴露 EventGroup 句柄给需要直接 wait 的高级用法 */
EventGroupHandle_t decision_engine_get_event_group(void);
