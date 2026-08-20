#pragma once

/* ================================================================
 * asr_client — 百度短语音识别（ASR）
 * ----------------------------------------------------------------
 * PCM 16kHz/16bit/mono → RAW HTTP body → vop.baidu.com/server_api
 * 返回识别文字
 * ================================================================ */

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>

/* 异步回调：err==ESP_OK 时 recognized_text 有效 */
typedef void (*asr_result_cb_t)(esp_err_t err, const char *recognized_text);

/* 初始化（当前仅打印日志） */
esp_err_t asr_client_init(void);

/* 异步：上传 PCM 音频 + 等待识别结果 → 回调 */
esp_err_t asr_client_recognize_async(const uint8_t *pcm_data, size_t pcm_len,
                                      asr_result_cb_t cb);
