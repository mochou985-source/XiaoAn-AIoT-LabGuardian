#pragma once
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Producer returns a malloc buffer owned by HTTP server. */
typedef char *(*cam_web_product_json_cb_t)(const char *node_id);
void cam_web_set_product_json_cb(cam_web_product_json_cb_t cb);
/* Authenticated, bounded advisory notices only; no actuator commands. */
typedef esp_err_t (*cam_web_vision_notice_cb_t)(const char *json);
void cam_web_set_vision_notice_cb(cam_web_vision_notice_cb_t cb);
esp_err_t cam_web_start(void);
void cam_web_stop(void);
#ifdef __cplusplus
}
#endif
