#pragma once

#include <stddef.h>

/* ================================================================
 * ui_manager — MIPI DSI LCD + LVGL 安全中控
 * ----------------------------------------------------------------
 * 首页采用应用启动器布局；人脸识别进入独立全屏 ESP-WHO 风格界面。
 * 主要职责：
 *   1. 初始化 MIPI DSI + EK79007 屏幕与 LVGL；
 *   2. 绘制身份准入、智能巡检、风险大脑、安全简报、远程后台、处置中心；
 *   3. 接收传感器、风险、人脸、语音状态并刷新 UI。
 *
 * 分辨率 / Tick 周期 见 project_config.h 的 CFG_LCD_* / CFG_LVGL_*。
 * ================================================================ */

#include "esp_err.h"
#include "sensor_manager.h"
#include "project_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 警报级别（控制控件颜色与播报力度） */
typedef enum {
    UI_ALERT_NONE = 0,
    UI_ALERT_WARNING,
    UI_ALERT_DANGER,
} ui_alert_level_t;

/* Face-frame colour conveys verification state, not merely whether a face is
 * present.  Keeping "detected" separate from "rejected" prevents a normal
 * pending face from being shown as an access failure. */
typedef enum {
    UI_FACE_BOX_PENDING = 0,
    UI_FACE_BOX_AUTHORIZED,
    UI_FACE_BOX_REJECTED,
} ui_face_box_state_t;

/* 初始化：LCD 上电、LVGL 启动、构建仪表盘 */
esp_err_t ui_manager_init(void);

/* 由 ui_task 高频调用：驱动 LVGL tick + 处理动画 */
void      ui_manager_tick(void);

/* 用最新传感器值刷新仪表盘各控件 */
void      ui_manager_update_dashboard(const sensor_data_t *data);

/* 即时刷新门禁卡（舵机开/锁门时立即调用，不必等下一帧仪表盘刷新） */
void      ui_manager_set_door(bool open);

/* 顶部报警条（颜色随级别变化） */
void      ui_manager_show_alert(ui_alert_level_t level, const char *msg);

/* 人脸识别结果区显示 */
void      ui_manager_show_face_result(bool authorized, const char *name);
void      ui_manager_show_face_box(bool visible, ui_face_box_state_t state,
                                   int x1, int y1, int x2, int y2,
                                   uint32_t src_w, uint32_t src_h);

/* LLM 报警分析建议（滚动文本框） */
void      ui_manager_show_llm_suggestion(const char *text);
void      ui_manager_show_app_panel(const char *title,
                                    const char *subtitle,
                                    const char *body);

/* 风险大脑页面：刷新融合计算状态 */
void ui_manager_update_risk_state(float fused, float tier1, float anomaly,
                                  float vision, float conflict, const char *scene);

/* 安全简报页面：刷新日报统计与事件记录 */
void ui_manager_update_briefing_state(int patrols, int vision_abnormal,
                                      int sensor_alarms, int access_granted,
                                      int access_denied,
                                      const char *event1,
                                      const char *event2,
                                      const char *event3,
                                      const char *event4,
                                      const char *event5);

/* 智能巡检页面：缓存并即时刷新“结论-证据-建议”产品化结果卡。
 * risk < 0 表示仍在取图或分析，尚无有效风险分数。 */
void ui_manager_update_inspection_result(int patrols, int vision_abnormal,
                                         float risk, const char *status,
                                         const char *summary,
                                         const char *evidence,
                                         const char *action);

/* 读取最近一次巡检卡的结构化内容，供语音智能体解释。
 * 返回 false 表示尚无已完成的视觉结果。 */
bool ui_manager_get_inspection_result(int *patrols, float *risk,
                                      int64_t *age_ms,
                                      char *status, size_t status_size,
                                      char *summary, size_t summary_size,
                                      char *evidence, size_t evidence_size,
                                      char *action, size_t action_size);

typedef enum {
    UI_RESPONSE_DOOR_OPEN = 0,
    UI_RESPONSE_DOOR_CLOSE,
    UI_RESPONSE_FAN_ON,
    UI_RESPONSE_FAN_OFF,
    UI_RESPONSE_BUZZER_ON,
    UI_RESPONSE_BUZZER_OFF,
    UI_RESPONSE_ACK,
} ui_response_action_t;

typedef void (*ui_response_action_cb_t)(ui_response_action_t action);
void ui_manager_set_response_action_callback(ui_response_action_cb_t cb);
void ui_manager_update_response_state(bool door_open, bool fan_on,
                                      bool buzzer_on, bool acknowledged,
                                      const char *last_action);

/* VLM 场景违规告警（弹窗或横幅） */
void      ui_manager_show_vision_alert(const char *description);

/* WiFi 状态指示器（顶部标题栏右侧） */
void      ui_manager_set_wifi_status(bool connected, const char *ip);

/* 摄像头预览更新（jpeg=NULL 时显示占位提示） */
void      ui_manager_update_camera_preview(const uint8_t *jpeg, size_t len);

/* 摄像头 RGB565 图像直显（iw/ih=帧宽高，data 为 RGB565 像素） */
bool      ui_manager_update_camera_image(uint32_t iw, uint32_t ih,
                                         const uint8_t *data, size_t len);

/* 全屏日报展示 */
void      ui_manager_show_report(const char *report);

/* 获取共享 I2C 总线句柄（I2C_NUM_0, SDA=7, SCL=8），相机和触摸共用 */
#include "driver/i2c_master.h"
i2c_master_bus_handle_t ui_manager_get_i2c_bus(void);

/* 按钮 ID（布局中 4 个功能按钮） */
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
    BTN_COUNT
} ui_button_id_t;

/* 统一按钮回调：传递被点击的按钮 ID，由业务层分发 */
typedef void (*ui_btn_cb_t)(ui_button_id_t btn_id);

/* 获取摄像头预览 buffer 指针 + 尺寸（人脸识别直接复用，避免重复抓帧） */
const uint8_t *ui_manager_get_camera_buffer(uint32_t *w, uint32_t *h);

/* 注册按钮点击回调 */
void ui_manager_set_button_callback(ui_btn_cb_t cb);

/* ── FACE ID 弹窗（人脸管理：列表+注册+验证+删除） ── */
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

/* 更新弹窗内用户列表 */
void ui_manager_update_face_list(const char *users, int count);

/* 弹窗内显示状态消息（toast） */
void ui_manager_show_face_toast(const char *msg);

/* ── Demo 模式弹窗（离线演示场景选择） ── */
typedef enum {
    DEMO_YELLOW_WARN = 0,  /* 黄色预警：CO2超标/轻度烟雾 */
    DEMO_RED_ALARM,        /* 红色告警：极端烟雾+CO2，3s后VLM介入 */
    DEMO_NORMAL,           /* 全部重置：清除告警恢复正常 */
    DEMO_CANCEL,
} ui_demo_choice_t;

typedef void (*ui_demo_popup_cb_t)(ui_demo_choice_t choice);
void ui_manager_show_demo_popup(ui_demo_popup_cb_t cb);

/* 门禁结果显示（绿色/红色/黄色横幅覆盖摄像头预览区） */
void ui_manager_show_access_result(bool granted, const char *info);

/* ── 画面调节弹窗（环境光变化时在屏上微调 tone-map：白平衡 + 高光） ──
 * 参数语义与 vision_manager_set_color 一致：wb_r/g/b 为各通道增益%（30~300），
 * hilight 为高光压制%（20~100）。滑条变动时即时回调，由业务层下发给相机。 */
typedef void (*ui_cam_tune_cb_t)(int wb_r, int wb_g, int wb_b, int hilight);

/* 注册画面调节应用回调（通常接到 vision_manager_set_color） */
void ui_manager_set_cam_tune_cb(ui_cam_tune_cb_t cb);

/* 注册"调节结束保存"回调（弹窗关闭时触发一次，通常接到
 * vision_manager_save_color 写 NVS，避免拖滑块时狂写 flash） */
typedef void (*ui_cam_tune_save_cb_t)(void);
void ui_manager_set_cam_tune_save_cb(ui_cam_tune_save_cb_t cb);

/* 用相机当前实际值初始化滑条起点（开机后调一次，保证滑条与画面一致） */
void ui_manager_set_cam_tune_values(int wb_r, int wb_g, int wb_b, int hilight);

/* 打开画面调节弹窗（摄像头卡片齿轮按钮触发，也可业务层主动调） */
void ui_manager_show_cam_tune_popup(void);

/* ── 语音对话状态 UI ── */
typedef bool (*ui_voice_start_cb_t)(void);   /* true only after recording starts */
typedef void (*ui_voice_stop_cb_t)(void);
typedef void (*ui_voice_cancel_cb_t)(void);

/* 注册语音按钮长按回调（start_cb=按下>500ms触发, stop_cb=松手触发） */
void ui_manager_set_voice_longpress_cb(ui_voice_start_cb_t start_cb,
                                       ui_voice_stop_cb_t stop_cb);

/* 页面关闭是取消录音，不应复用“提交识别”回调。 */
void ui_manager_set_voice_cancel_cb(ui_voice_cancel_cb_t cancel_cb);

/* 唤醒词启动录音后，将屏幕交互同步为“点按结束”。 */
void ui_manager_begin_wake_voice_recording(void);

/* 页面切换时只清除录音交互状态；业务层随后丢弃 PCM 并释放网络 owner。 */
void ui_manager_cancel_voice_recording(void);

/* 音频达到上限时自动结束按钮状态并触发已注册的 stop_cb。 */
void ui_manager_finish_voice_recording(void);

/* 更新语音状态覆盖层文字（NULL=隐藏） */
void ui_manager_show_voice_status(const char *status_text);

/* 更新语音助手页面内状态 */
void ui_manager_update_voice_panel(const char *asr_state,
                                   const char *intent_state,
                                   const char *tool_state,
                                   const char *reply_text);

#ifdef __cplusplus
}
#endif
