#pragma once

/* ================================================================
 * uart_sensor — S3 → P4 UART 传感器接入
 * ----------------------------------------------------------------
 * UART1, RX=GPIO4, TX=GPIO5, 115200bps
 * 协议：JSON + \n，格式与 MQTT 传感器帧相同：
 *   {"temp":25.0,"humidity":60.0,"smoke":200,"co2":500,"tvoc":50}
 * Optional S3 integrity metadata (accepted without breaking legacy frames):
 *   "s3_uptime_ms", "s3_seq", "s3_quality_flags", "s3_warmup_pct".
 * `s3_uptime_ms` is the S3 monotonic time, not wall-clock time.
 * ================================================================ */

#include "esp_err.h"
#include "sensor_manager.h"

typedef void (*uart_sensor_cb_t)(sensor_data_t *data);

/* 初始化 UART1 并启动后台读取任务，cb 在每帧解析后被调用 */
esp_err_t uart_sensor_init(uart_sensor_cb_t cb);

/* 通过同一条 UART（P4 TX=GPIO5 → S3 GPIO44 RX）向 S3 下发一行命令。
 * 内部自动追加 '\n'。S3 侧用于驱动蜂鸣器/舵机等执行器。
 * 命令协议（文本行）：
 *   CMD:BUZ:1 / CMD:BUZ:0     蜂鸣器开/关
 *   CMD:DOOR:1 / CMD:DOOR:0   舵机开门/锁门
 *   CMD:FAN:<0-100>           风扇调速（0=停，100=全速；S3 GPIO41 PWM/GPIO42 方向）*/
void uart_sensor_send_cmd(const char *cmd);
