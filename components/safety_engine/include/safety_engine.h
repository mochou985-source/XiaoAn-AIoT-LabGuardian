#pragma once

/* ================================================================
 * safety_engine — 三层安全决策核心
 * ----------------------------------------------------------------
 * Action 总线：统一动作出口
 * Tier 1：硬规则（不依赖 AI/网络）
 * Control FSM：反馈控制状态机 + 防抖
 * ================================================================ */

#include "esp_err.h"
#include "sensor_manager.h"
#include "adaptive_baseline.h"
#include <stdint.h>
#include <stdbool.h>

/* ── Action 总线 ───────────────────────────────────────────────── */
typedef enum {
    ACT_SPEAK,      /* → synth6988 TTS */
    ACT_BUZZER,     /* → GPIO20 */
    ACT_PUSH,       /* → push_client 推送 */
    ACT_UI_ALERT,   /* → ui_manager 横幅 */
    ACT_UI_HINT,    /* → ui_manager 协导提示 */
    ACT_MQTT,       /* → comm_manager MQTT 发布 */
    ACT_LOG,        /* → 事件记录 */
} action_type_t;

typedef struct {
    action_type_t type;
    int           level;           /* 1-5 */
    char          content[256];
    int           tier;            /* 1/2/3 标记决策来源 */
    const char   *actor;           /* K230 提供的身份（可为 NULL） */
} action_t;

/* Action 扩展回调（由 main.c 注册，处理 SPEAK/PUSH/UI_ALERT 等） */
typedef void (*action_cb_t)(action_t *a);
void safety_engine_set_action_cb(action_cb_t cb);

/* 唯一出口：所有系统反应走此函数 */
void action_execute(action_t *a);

/* ── Tier 1 硬规则 ─────────────────────────────────────────────── */
/* 返回 true 表示触发了一条或多条规则 */
bool tier1_check(sensor_data_t *s);

/* 传感器数据 → 0-1 风险值（供 FSM 使用，后续由 Tier2 D-S 融合替代） */
float tier1_risk_score(sensor_data_t *s);

/* 带基线的风险评分：基线就绪时用 z-score 相对偏差替代固定阈值，
 * 使正常 25°C 的实验室在温度升至 28°C(+3°C) 时能被检测到，
 * 而非仅依赖 30°C 绝对阈值。基线未就绪时退化为 tier1_risk_score。 */
float tier1_risk_score_with_baseline(sensor_data_t *s, adaptive_baseline_t *ab);

/* ── 控制 FSM ──────────────────────────────────────────────────── */
typedef enum {
    S_LEARNING,   /* 30s 自适应基线学习中 */
    S_NORMAL,     /* 正常监控 */
    S_ALERT,      /* 告警确认（防抖） */
    S_ACTION,     /* 执行响应 */
    S_RECOVERY,   /* 恢复观察 */
} fsm_state_t;

typedef struct {
    fsm_state_t state;
    float       fused_risk;
    int64_t     state_entered;
    int         alert_confirm_ms;
    int         recovery_ms;
} control_fsm_t;

void fsm_init(control_fsm_t *fsm);
void fsm_tick(control_fsm_t *fsm, float incoming_risk);
const char *fsm_state_name(fsm_state_t s);

/* ── 模块初始化 ────────────────────────────────────────────────── */
esp_err_t safety_engine_init(void);
