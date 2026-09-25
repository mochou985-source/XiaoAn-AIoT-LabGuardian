#pragma once

/* ================================================================
 * ui_manager - Safety-first laboratory dashboard
 * ----------------------------------------------------------------
 * Clean chat-based interface for a voice assistant with face
 * recognition support.  Hardware init (MIPI DSI, EK79007, GT911)
 * is preserved from the original LabGuardian dashboard.
 *
 * Resolution: 1024×600 landscape
 * ================================================================ */

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "project_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Alert levels ── */
typedef enum {
    UI_ALERT_NONE = 0,
    UI_ALERT_INFO,
    UI_ALERT_WARNING,
    UI_ALERT_ERROR,
} ui_alert_level_t;

/* ── Face box states ── */
typedef enum {
    UI_FACE_BOX_PENDING = 0,
    UI_FACE_BOX_AUTHORIZED,
    UI_FACE_BOX_REJECTED,
} ui_face_box_state_t;

/* ═══════════════════════════════════════════════════════════════
 * Core lifecycle
 * ═══════════════════════════════════════════════════════════════ */
esp_err_t ui_manager_init(void);
void ui_manager_tick(void);
i2c_master_bus_handle_t ui_manager_get_i2c_bus(void);

/* ═══════════════════════════════════════════════════════════════
 * Status bar (top strip, 40px)
 * ═══════════════════════════════════════════════════════════════ */
void ui_manager_set_time(const char *time_str);
void ui_manager_set_wifi_status(bool connected, const char *ip);
void ui_manager_set_voice_status(const char *status);  /* "待命","录音中","识别中","回复中" */
void ui_manager_set_face_status(const char *name);      /* NULL → "未识别" */

/* ═══════════════════════════════════════════════════════════════
 * Chat messages
 * ═══════════════════════════════════════════════════════════════ */
void ui_manager_add_user_message(const char *text);
void ui_manager_add_assistant_message(const char *text);
void ui_manager_update_assistant_streaming(const char *text);  /* streaming append */
void ui_manager_clear_chat(void);

/* ═══════════════════════════════════════════════════════════════
 * Alert bar (below status bar)
 * ═══════════════════════════════════════════════════════════════ */
void ui_manager_show_alert(ui_alert_level_t level, const char *msg);

/* ═══════════════════════════════════════════════════════════════
 * Face recognition popup (centered modal)
 * ═══════════════════════════════════════════════════════════════ */
typedef enum {
    FACE_POPUP_VERIFY = 0,
    FACE_POPUP_REGISTER,
    FACE_POPUP_DELETE,
    FACE_POPUP_CLOSE,
} ui_face_popup_choice_t;

typedef void (*ui_face_popup_cb_t)(ui_face_popup_choice_t choice, const char *name);
void ui_manager_show_face_popup(ui_face_popup_cb_t cb);
void ui_manager_hide_face_popup(void);
bool ui_manager_is_face_popup_visible(void);
void ui_manager_update_face_list(const char *users, int count);
void ui_manager_show_face_toast(const char *msg);
void ui_manager_show_face_result(bool authorized, const char *name);
void ui_manager_show_face_box(bool visible, ui_face_box_state_t state,
                              int x1, int y1, int x2, int y2,
                              uint32_t src_w, uint32_t src_h);

/* ═══════════════════════════════════════════════════════════════
 * Camera preview (for face recognition page)
 * ═══════════════════════════════════════════════════════════════ */
void ui_manager_update_camera_preview(const uint8_t *jpeg, size_t len);
bool ui_manager_update_camera_image(uint32_t iw, uint32_t ih,
                                    const uint8_t *data, size_t len);
const uint8_t *ui_manager_get_camera_buffer(uint32_t *w, uint32_t *h);

/* Legacy no-op hooks. Maix scene frames are for AI/web, never this LCD. */
bool ui_manager_update_patrol_image(uint32_t w, uint32_t h,
                                    const uint8_t *rgb565, size_t len);
void ui_manager_clear_patrol_image(const char *status);
void ui_manager_set_patrol_status(bool connected, const char *status);

/* ═══════════════════════════════════════════════════════════════
 * Voice button (long-press to record)
 * ═══════════════════════════════════════════════════════════════ */
typedef bool (*ui_voice_start_cb_t)(void);    /* true once recording starts */
typedef void (*ui_voice_stop_cb_t)(void);
typedef void (*ui_voice_cancel_cb_t)(void);

void ui_manager_set_voice_longpress_cb(ui_voice_start_cb_t start_cb,
                                       ui_voice_stop_cb_t stop_cb);
void ui_manager_set_voice_cancel_cb(ui_voice_cancel_cb_t cancel_cb);
void ui_manager_begin_wake_voice_recording(void);
void ui_manager_cancel_voice_recording(void);
void ui_manager_finish_voice_recording(void);

/* ═══════════════════════════════════════════════════════════════
 * Status overlay (floating notification)
 * ═══════════════════════════════════════════════════════════════ */
void ui_manager_show_voice_status(const char *status_text);

/* ═══════════════════════════════════════════════════════════════
 * Legacy compatibility interfaces (called from other components;
 * prefer typed snapshots for new monitoring integrations)
 * ═══════════════════════════════════════════════════════════════ */
typedef enum {
    BTN_FACE_ID = 0,
    BTN_INSPECTION,
    BTN_START_PATROL,
    BTN_RISK_MIND,
    BTN_BRIEFING,
    BTN_WEB_CONSOLE,
    BTN_RESPONSE_CENTER,
    BTN_VOICE_QUERY,
    BTN_GENERATE_REPORT,
    BTN_FAN_ON,
    BTN_FAN_OFF,
    BTN_DOOR_OPEN,
    BTN_DOOR_CLOSE,
    BTN_BUZZER_ON,
    BTN_BUZZER_OFF,
    BTN_COUNT
} ui_button_id_t;

typedef void (*ui_btn_cb_t)(ui_button_id_t btn_id);
typedef void (*ui_response_action_cb_t)(int action);
typedef void (*ui_cam_tune_cb_t)(int wb_r, int wb_g, int wb_b, int hilight);
typedef void (*ui_cam_tune_save_cb_t)(void);

/* Existing integration signatures remain available. */
void ui_manager_show_llm_suggestion(const char *text);
void ui_manager_update_voice_panel(const char *a, const char *b,
                                   const char *c, const char *d);
void ui_manager_update_dashboard(const void *data);
void ui_manager_set_door(bool open);
void ui_manager_show_app_panel(const char *title, const char *subtitle,
                               const char *body);
/* NULL/empty URL presents offline status without a QR code. The caller
 * supplies the real reachable HTTP(S) address, never a placeholder. */
void ui_manager_show_web_console(const char *url);
/* Local actuator controls plus monitor-owned event acknowledgement/reset. */
void ui_manager_show_response_center(const char *body);
/* Safe to publish from the command worker; LVGL applies it on the next tick. */
void ui_manager_set_actuator_feedback(const char *text);
void ui_manager_update_risk_state(float fused, float tier1, float anomaly,
                                  float vision, float conflict,
                                  const char *scene);
void ui_manager_update_briefing_state(int patrols, int vision_abnormal,
                                      int sensor_alarms, int access_granted,
                                      int access_denied,
                                      const char *event1, const char *event2,
                                      const char *event3, const char *event4,
                                      const char *event5);
void ui_manager_update_inspection_result(int patrols, int vision_abnormal,
                                         float risk, const char *status,
                                         const char *summary,
                                         const char *evidence,
                                         const char *action);
bool ui_manager_get_inspection_result(int *patrols, float *risk,
                                      int64_t *age_ms,
                                      char *status, size_t status_size,
                                      char *summary, size_t summary_size,
                                      char *evidence, size_t evidence_size,
                                      char *action, size_t action_size);
void ui_manager_update_response_state(bool door_open, bool fan_on,
                                      bool buzzer_on, bool acknowledged,
                                      const char *last_action);
void ui_manager_set_response_action_callback(ui_response_action_cb_t cb);
void ui_manager_show_vision_alert(const char *description);
void ui_manager_show_report(const char *report);
void ui_manager_set_button_callback(ui_btn_cb_t cb);
void ui_manager_show_access_result(bool granted, const char *info);
void ui_manager_show_demo_popup(void (*cb)(int choice));
void ui_manager_set_cam_tune_cb(ui_cam_tune_cb_t cb);
void ui_manager_set_cam_tune_save_cb(ui_cam_tune_save_cb_t cb);
void ui_manager_set_cam_tune_values(int wb_r, int wb_g, int wb_b, int hilight);
void ui_manager_show_cam_tune_popup(void);

/* Typed safety and voice view models. Fixed strings are copied. */
typedef enum {
    UI_SAFETY_UNKNOWN = 0, UI_SAFETY_NORMAL, UI_SAFETY_WARNING,
    UI_SAFETY_DANGER, UI_SAFETY_OFFLINE, UI_SAFETY_RECOVERING
} ui_safety_level_t;

typedef enum {
    UI_NODE_OFFLINE = 0, UI_NODE_UNKNOWN, UI_NODE_READY, UI_NODE_WARNING,
    UI_NODE_ERROR
} ui_node_state_t;

typedef struct {
    ui_safety_level_t level;
    bool sensor_online;
    bool dht_valid;
    bool gas_valid;
    bool smoke_valid;
    uint32_t sensor_age_ms;
    uint32_t sensor_sample_count;
    uint8_t sensor_warmup_pct;
    bool sensor_warmup_valid;
    bool sensor_warming;
    uint32_t sensor_ttl_ms;       /* zero defaults to 6000 */
    float temperature_c;
    float humidity_pct;
    float smoke_raw;
    float eco2_ppm;
    float tvoc_ppb;
    bool critical_latched;
    bool acknowledged;
    bool recovery_ready;
    bool thresholds_calibrated;
    unsigned pending_events;
    ui_node_state_t vision_state;
    uint32_t vision_age_ms;
    uint32_t vision_ttl_ms;       /* zero defaults to 3000 */
    char risk_source[160];
    char next_action[160];
    char vision_summary[128];
} ui_safety_snapshot_t;

typedef enum {
    UI_VOICE_IDLE = 0, UI_VOICE_LISTENING, UI_VOICE_RECOGNIZING,
    UI_VOICE_THINKING, UI_VOICE_SPEAKING, UI_VOICE_CANCELLED, UI_VOICE_ERROR
} ui_voice_phase_t;

/* reset=false acknowledges only; reset=true is a REQUEST for monitor to
 * validate recovery conditions. The UI never clears a latched safety event. */
typedef void (*ui_safety_action_cb_t)(bool reset);
void ui_manager_update_safety(const ui_safety_snapshot_t *snapshot);
void ui_manager_set_safety_action_callback(ui_safety_action_cb_t cb);
void ui_manager_set_voice_phase(ui_voice_phase_t phase, const char *detail);
/* 0=safety, 1=guidance, 2=local face recognition popup. */
void ui_manager_select_page(unsigned page);

#ifdef __cplusplus
}
#endif
