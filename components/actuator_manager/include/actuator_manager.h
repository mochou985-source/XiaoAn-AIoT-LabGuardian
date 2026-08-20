#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

/* ── 生命周期 ──────────────────────────────────────────────────── */
esp_err_t actuator_manager_init(void);

typedef void (*actuator_door_state_cb_t)(bool open);
void actuator_set_door_state_callback(actuator_door_state_cb_t cb);

/* ── 蜂鸣器 ───────────────────────────────────────────────────── */
void actuator_set_buzzer(bool on);
void actuator_trigger_voice_alert(void);

/* ── 风扇（S3 GPIO41/42，经 UART 下发，PWM 调速）─────────────────── */
/* 设置风扇转速：speed_pct 0=停，1~100=占空比百分比（自动钳位） */
void actuator_set_fan(int speed_pct);

/* 便捷开关：on=true 全速(100%)，false=停 */
void actuator_set_fan_on(bool on);

/* ── 舵机门禁 ─────────────────────────────────────────────────── */
/* 直接设门态：true=开门(90°)，false=锁门(0°) */
void actuator_set_door(bool unlock);

/* 开门并在 hold_ms 毫秒后自动锁回；hold_ms=0 用默认配置值 */
void actuator_door_open_then_close(uint32_t hold_ms);

/* 查询当前门态 */
bool actuator_door_is_open(void);
bool actuator_fan_is_on(void);
bool actuator_buzzer_is_on(void);
