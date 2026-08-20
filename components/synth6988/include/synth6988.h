#pragma once

/* ================================================================
 * synth6988 — SYN6988 语音合成模块驱动（UART1, 9600bps）
 *
 * 模块 RX 接 P4 GPIO32 (TX)，模块 TX 可选接 P4 GPIO33 (RX) 用于
 * 播放结束状态；引脚定义以 project_config.h 为准。
 * 文本编码 GBK，内部通过 iconv 从 UTF-8 转换。
 * ================================================================ */

#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>

/* 初始化 UART1 */
esp_err_t synth6988_init(void);

/* 播报文本（UTF-8 编码，内部转 GBK） */
void synth6988_speak(const char *text);

/* 停止播报 */
void synth6988_stop(void);

/* 设置音量 0-15 */
void synth6988_set_volume(uint8_t vol);

/* 播报 UTF-8 文本（Unicode 模式 ENC=0x03，支持任意中文） */
void synth6988_speak_utf8(const char *utf8_text);

/* 强制重播：仅跳过短时去重，不抢占或淘汰已排队消息。 */
void synth6988_speak_utf8_force(const char *utf8_text);

/* 等待 SYN6988 播完（读 RX 的 0x4F 状态字节），timeout_ms 超时后强制继续 */
void synth6988_wait_done(uint32_t timeout_ms);

/* 播报任务或队列中仍有语音时返回 true，供 WakeNet 做自唤醒抑制。 */
bool synth6988_is_busy(void);
