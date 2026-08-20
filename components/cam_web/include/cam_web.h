#pragma once

/*
 * LabGuardian local LAN web console.
 *
 * The P4 camera is owned by the local ESP-WHO face-recognition UI. This module
 * only exposes a lightweight data/control backend on port 80:
 *   http://<P4-IP>/
 *   http://<P4-IP>/api/status
 *   http://<P4-IP>/api/action?cmd=...
 */

#include "esp_err.h"
#include "sensor_manager.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*cam_web_status_cb_t)(sensor_data_t *out);
void cam_web_set_status_cb(cam_web_status_cb_t cb);

typedef struct {
    float fused_risk;
    float env_load;
    float sensor_risk;
    float baseline_risk;
    float vision_risk;
    bool  baseline_ready;

    float temp_base;
    float temp_sigma;
    float temp_z;
    float humidity_base;
    float humidity_sigma;
    float humidity_z;
    float co2_base;
    float co2_sigma;
    float co2_z;
    float smoke_base;
    float smoke_sigma;
    float smoke_z;
    float tvoc_base;
    float tvoc_sigma;
    float tvoc_z;

    int   scene_id;
    const char *scene_name;

    int patrols;
    int vision_abnormal;
    int sensor_alarms;
    int access_granted;
    int access_denied;

    /* Latest explicit P4 face verification event.  This is deliberately
     * separate from the access counters: the Web console may use it to offer
     * account binding, but it must never infer teacher/control permission. */
    uint32_t identity_boot_id;
    uint32_t identity_seq;
    int      identity_age_ms;
    bool     identity_authorized;
    float    identity_confidence;
    char     identity_name[32];

    const char *event1;
    const char *event2;
    const char *event3;
    const char *event4;
    const char *event5;
} cam_web_risk_status_t;

typedef void (*cam_web_risk_cb_t)(cam_web_risk_status_t *out);
void cam_web_set_risk_cb(cam_web_risk_cb_t cb);

/* Store the latest K230 patrol JPEG for the LAN web console.
 * The buffer is copied internally; caller keeps ownership of jpeg.
 */
esp_err_t cam_web_update_patrol_jpeg(const uint8_t *jpeg, size_t len);

esp_err_t cam_web_start(void);
void cam_web_stop(void);

#ifdef __cplusplus
}
#endif
