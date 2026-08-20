/* ================================================================
 * actuator_manager.c — 执行器管理（蜂鸣器 + 舵机门禁）
 * ----------------------------------------------------------------
 * 2026-06-16 改动：蜂鸣器与舵机已物理迁移到 S3 传感器节点
 *   - 蜂鸣器 → S3 GPIO2
 *   - 舵机   → S3 GPIO1
 * 本组件不再直接驱动 P4 的 GPIO/LEDC，而是通过 UART3
 * （P4 TX=GPIO5 → S3 GPIO44 RX）向 S3 下发文本命令，由 S3 执行。
 *
 * 对外 API 完全保持不变（decision_engine / main 无需改动）。
 * 自动关门倒计时仍由 P4 维护，到期再向 S3 发"锁门"命令，
 * 这样 S3 侧保持无状态、只负责执行。
 * ================================================================ */

#include "actuator_manager.h"
#include "project_config.h"
#include "uart_sensor.h"          /* uart_sensor_send_cmd() */
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include <stdio.h>

static const char *TAG = "Actuator";

static TimerHandle_t s_close_timer = NULL;
static volatile bool s_door_open   = false;
static volatile bool s_fan_on      = false;
static volatile bool s_buzzer_on   = false;

void actuator_set_door_state_callback(actuator_door_state_cb_t cb)
{
    (void)cb;
}

/* ── 定时器回调：到时自动锁门 ───────────────────────────────── */
static void door_close_timer_cb(TimerHandle_t xTimer)
{
    (void)xTimer;
    actuator_set_door(false);
    ESP_LOGI(TAG, "Door auto-locked after timeout");
}

/* ── 初始化 ─────────────────────────────────────────────────── */
esp_err_t actuator_manager_init(void)
{
    /* 执行器现在挂在 S3 上，P4 这边只需维护自动关门定时器。
     * 实际的 GPIO/LEDC 初始化在 S3 固件里完成。 */
    s_door_open = false;

    /* 自动关门定时器（one-shot） */
    s_close_timer = xTimerCreate("door_close",
                                  pdMS_TO_TICKS(CFG_ACT_SERVO_OPEN_MS),
                                  pdFALSE,   /* 单次 */
                                  NULL,
                                  door_close_timer_cb);
    if (!s_close_timer) {
        ESP_LOGE(TAG, "xTimerCreate failed");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Actuators on S3 via UART (buzzer=GPIO2, servo=GPIO1)");
    return ESP_OK;
}

/* ── 蜂鸣器（命令下发到 S3）─────────────────────────────────── */
void actuator_set_buzzer(bool on)
{
    s_buzzer_on = on;
    uart_sensor_send_cmd(on ? "CMD:BUZ:1" : "CMD:BUZ:0");
}

void actuator_trigger_voice_alert(void) { /* 由 audio_manager 实现 */ }

/* ── 风扇（命令下发到 S3 GPIO41/42，S3 用 LEDC PWM 调速）──────────── */
void actuator_set_fan(int speed_pct)
{
    if (speed_pct < 0)   speed_pct = 0;
    if (speed_pct > 100) speed_pct = 100;
    s_fan_on = speed_pct > 0;
    char cmd[16];
    snprintf(cmd, sizeof(cmd), "CMD:FAN:%d", speed_pct);
    uart_sensor_send_cmd(cmd);
    ESP_LOGI(TAG, "Fan: %d%%", speed_pct);
}

void actuator_set_fan_on(bool on)
{
    actuator_set_fan(on ? 100 : 0);
}

/* ── 舵机门禁 API（命令下发到 S3）───────────────────────────── */

void actuator_set_door(bool unlock)
{
    s_door_open = unlock;
    uart_sensor_send_cmd(unlock ? "CMD:DOOR:1" : "CMD:DOOR:0");
    ESP_LOGI(TAG, "Door: %s", unlock ? "UNLOCKED (open)" : "LOCKED");
}

/* 开门 + 倒计时自动锁回 */
void actuator_door_open_then_close(uint32_t hold_ms)
{
    if (hold_ms == 0) hold_ms = CFG_ACT_SERVO_OPEN_MS;
    actuator_set_door(true);
    if (s_close_timer) {
        /* 无论之前是否在计时，重新装填并启动 */
        xTimerChangePeriod(s_close_timer, pdMS_TO_TICKS(hold_ms), 0);
        xTimerStart(s_close_timer, 0);
    }
    ESP_LOGI(TAG, "Door opened — will auto-lock in %lu ms", (unsigned long)hold_ms);
}

bool actuator_door_is_open(void) { return s_door_open; }
bool actuator_fan_is_on(void) { return s_fan_on; }
bool actuator_buzzer_is_on(void) { return s_buzzer_on; }
