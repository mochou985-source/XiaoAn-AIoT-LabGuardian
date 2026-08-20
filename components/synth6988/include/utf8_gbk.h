#pragma once

#include "esp_err.h"

/* UTF-8 → SYN6988 串行播报
 * 内部维护一个 FreeRTOS 队列，多条告警按顺序播报，不互相打断。
 * 使用前必须调用 synth6988_speak_utf8_init() 一次。 */

/* 初始化队列和播报任务，在 synth6988_init() 之后调用 */
esp_err_t synth6988_speak_utf8_init(void);

/* 将整次 UTF-8 请求复制到 PSRAM 后按 FIFO 入队；worker 内部自然分句。
 * 仅抑制短时间内完全相同的重复请求；队满会记录日志并拒绝本次请求。 */
void synth6988_speak_utf8(const char *utf8_text);

/* 同上，但只跳过短时去重并使用更长入队等待；不会抢占或淘汰旧消息。 */
void synth6988_speak_utf8_force(const char *utf8_text);
