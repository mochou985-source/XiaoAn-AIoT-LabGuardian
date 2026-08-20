#pragma once

/* ================================================================
 * face_recognizer - P4 本地 ESP-WHO 人脸识别组件
 * ----------------------------------------------------------------
 * 人脸摄像头和 ESP-WHO 均只运行在 P4。
 * K230 USB 客户端只负责巡检 JPEG，不参与任何人脸事件。
 * ================================================================ */

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>
#include "k230_client.h"  // k230_result_type_t, k230_result_cb_t

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化 ESP-WHO 人脸流水线：detector + recognizer + SPIFFS DB */
esp_err_t face_recognizer_init(void);
esp_err_t face_recognizer_start_runtime(void);

/* 人脸结果回调：沿用历史 k230_result_type_t/k230_result_cb_t 类型 */
void face_recognizer_set_callback(k230_result_cb_t cb);

/* 喂入一帧 RGB565 数据；有待处理命令且检测间隔满足时执行识别/注册 */
void face_recognizer_feed_frame(const uint8_t *rgb565, uint32_t width, uint32_t height);

/* P4 本地人脸命令 */
esp_err_t face_recognizer_verify(void);
esp_err_t face_recognizer_register(const char *name);
esp_err_t face_recognizer_list(void);
esp_err_t face_recognizer_delete(const char *name);
void face_recognizer_cancel_pending(void);

/* 当前已注册用户数 */
int face_recognizer_get_count(void);

#ifdef __cplusplus
}
#endif
