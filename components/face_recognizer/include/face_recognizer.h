#pragma once

/* ================================================================
 * face_recognizer - P4 本地 ESP-WHO 人脸识别组件
 * ----------------------------------------------------------------
 * 人脸摄像头和 ESP-WHO 均只运行在 P4。
 * MaixCAM Pro 只负责现场巡检；不参与本地人脸事件。
 * ================================================================ */

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef enum {
    FACE_AUTHORIZED = 0, FACE_UNKNOWN, FACE_NO_FACE, FACE_REGISTERED,
    FACE_READY, FACE_USER_LIST, FACE_DELETED, FACE_DELETE_FAIL, FACE_NO_DATABASE,
    FACE_STORAGE_UNAVAILABLE
} face_result_type_t;
typedef void (*face_result_cb_t)(face_result_type_t type, const char *name,
                                 float confidence, int db_count, const char *users);

#ifdef __cplusplus
extern "C" {
#endif

/* Detector initialization is independent of persistent identity storage.
 * ESP_OK may mean detection-only mode; query storage state before enrolling.
 * Existing/nonblank or unreadable storage is never formatted. Only an exact
 * storage partition fully verified as erased may be initialized once. */
esp_err_t face_recognizer_init(void);
esp_err_t face_recognizer_start_runtime(void);
bool face_recognizer_storage_ready(void);
esp_err_t face_recognizer_storage_error(void);

/* 人脸结果回调：仅记录本机识别结果，不赋予教师或执行器权限 */
void face_recognizer_set_callback(face_result_cb_t cb);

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
