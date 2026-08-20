/* ================================================================
 * ui_manager — LVGL 仪表盘（新版布局：摄像头 + 数据 + AI + 按钮）
 * ================================================================ */

#include "ui_manager.h"
#include "lv_font_chinese.h"
#include "project_config.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_ek79007.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lcd_touch.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

LV_FONT_DECLARE(lv_font_chinese_16);
LV_FONT_DECLARE(lv_font_chinese_20);

static const char *TAG = "UIMgr";

/* ── Button names (debug) & labels (display) ── */
static const char *s_btn_names[] = {
    "IDENTITY",
    "INSPECTION",
    "START_PATROL",
    "RISK_MIND",
    "BRIEFING",
    "WEB_CONSOLE",
    "RESPONSE_CENTER",
    "VOICE_QUERY",
    "GENERATE_REPORT",
};

/* ── Unified button callback ── */
static ui_btn_cb_t s_btn_cb = NULL;
static bool s_voice_suppress_click = false;

/* ── LCD handles ── */
static esp_lcd_dsi_bus_handle_t  s_dsi_bus = NULL;
static esp_lcd_panel_io_handle_t s_dbi_io  = NULL;
static esp_lcd_panel_handle_t    s_panel   = NULL;
static lv_display_t             *s_display = NULL;
static i2c_master_bus_handle_t   s_shared_i2c_bus = NULL;  /* 与相机 SCCB 共享的 I2C 总线 */
static esp_lcd_touch_handle_t    s_touch_handle = NULL;    /* GT911 调试用 */

/* ── Color palette ── */
#define COLOR_BG        lv_color_hex(0x0a1628)
#define COLOR_SURFACE   lv_color_hex(0x132238)
#define COLOR_PRIMARY   lv_color_hex(0x2196f3)
#define COLOR_ACCENT    lv_color_hex(0x00bcd4)
#define COLOR_SUCCESS   lv_color_hex(0x27ae60)
#define COLOR_WARNING   lv_color_hex(0xf39c12)
#define COLOR_DANGER    lv_color_hex(0xe74c3c)
#define COLOR_TEXT      lv_color_hex(0xeceff1)
#define COLOR_MUTED     lv_color_hex(0x78909c)
#define COLOR_BORDER    lv_color_hex(0x1e4d7a)
#define COLOR_DIVIDER   lv_color_hex(0x2a5f8f)
#define COLOR_TITLE_BG  lv_color_hex(0x0f1f38)

/* ── Widget handles ── */
static lv_obj_t *s_label_temp     = NULL;
static lv_obj_t *s_label_humidity = NULL;
static lv_obj_t *s_label_co2      = NULL;
static lv_obj_t *s_label_tvoc     = NULL;
static lv_obj_t *s_label_smoke    = NULL;
static lv_obj_t *s_label_door     = NULL;
static lv_obj_t *s_alert_bar      = NULL;
static lv_obj_t *s_label_alert    = NULL;
static lv_obj_t *s_label_face     = NULL;
static lv_obj_t *s_label_llm      = NULL;
static lv_obj_t *s_label_status   = NULL;  // LLM/face status line
static lv_obj_t *s_stat_daily     = NULL;
static lv_obj_t *s_stat_score     = NULL;
static lv_obj_t *s_stat_alerts    = NULL;
static lv_obj_t *s_home_risk      = NULL;
static lv_obj_t *s_home_env       = NULL;
static lv_obj_t *s_home_patrol    = NULL;
static lv_obj_t *s_home_decision  = NULL;
static lv_obj_t *s_label_wifi     = NULL;
static lv_obj_t *s_camera_preview = NULL;
static lv_obj_t *s_label_camera_status = NULL;
static lv_obj_t *s_camera_img = NULL;
static lv_obj_t *s_face_box = NULL;
static lv_obj_t *s_face_popup_camera = NULL;
static lv_obj_t *s_face_popup_img = NULL;
static lv_obj_t *s_face_popup_box = NULL;
static lv_obj_t *s_face_popup_status = NULL;
static lv_obj_t *s_app_panel = NULL;
static lv_image_dsc_t s_camera_img_dsc = {0};
static uint8_t *s_camera_img_buf = NULL;
static uint32_t s_camera_img_w = 0;
static uint32_t s_camera_img_h = 0;
static bool     s_camera_img_active = false;   /* first-frame init done */
static int32_t  s_cached_preview_w = 0;        /* avoid redundant layout */
static int32_t  s_cached_preview_h = 0;

/* ── App page cached data ── */
static sensor_data_t s_last_ui_sensor = {0};
static bool s_have_ui_sensor = false;
static float s_ui_risk_fused = 0.0f;
static float s_ui_risk_tier1 = 0.0f;
static float s_ui_risk_anomaly = 0.0f;
static float s_ui_risk_vision = 0.0f;
static float s_ui_risk_conflict = 0.0f;
static char s_ui_risk_scene[32] = "NORMAL";
static int s_ui_patrols = 0;
static int s_ui_vision_abnormal = 0;
static int s_ui_sensor_alarms = 0;
static int s_ui_access_granted = 0;
static int s_ui_access_denied = 0;
static char s_ui_event1[96] = "暂无事件";
static char s_ui_event2[96] = "等待巡检";
static char s_ui_event3[96] = "日报未发送";
static char s_ui_event4[96] = "无更多事件";
static char s_ui_event5[96] = "无更多事件";
static float s_ui_inspection_risk = -1.0f;
static char s_ui_inspection_status[48] = "等待巡检";
static char s_ui_inspection_summary[160] = "点按开始巡检，系统将获取一张K230现场图像。";
static char s_ui_inspection_evidence[256] = "尚无视觉证据";
static char s_ui_inspection_action[160] = "巡检结果会同时进入风险融合与远程后台。";
static int64_t s_ui_inspection_updated_ms = 0;
static char s_ui_voice_asr[64] = "待命";
static char s_ui_voice_intent[64] = "待命";
static char s_ui_voice_tool[64] = "待命";
static char s_ui_voice_user[384] = "还没有收到问题";
static char s_ui_voice_reply[1024] = "可以问我电子、物理或化学基础实验，也可以查询实验室状态。";

static void ui_utf8_copy(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0 || !src) return;
    size_t src_len = strlen(src);
    size_t copy_len = src_len < dst_size ? src_len : dst_size - 1;
    if (copy_len < src_len) {
        while (copy_len > 0 && ((unsigned char)src[copy_len] & 0xC0U) == 0x80U) {
            copy_len--;
        }
    }
    memcpy(dst, src, copy_len);
    dst[copy_len] = '\0';
}
static lv_obj_t *s_voice_page_asr = NULL;
static lv_obj_t *s_voice_page_intent = NULL;
static lv_obj_t *s_voice_page_tool = NULL;
static lv_obj_t *s_voice_page_user = NULL;
static lv_obj_t *s_voice_page_reply = NULL;
static lv_obj_t *s_voice_hold_label = NULL;
static ui_voice_start_cb_t s_voice_start_cb = NULL;
static ui_voice_stop_cb_t s_voice_stop_cb  = NULL;
static ui_voice_cancel_cb_t s_voice_cancel_cb = NULL;
static volatile bool        s_voice_active   = false;
static lv_obj_t            *s_voice_overlay  = NULL;
static lv_obj_t            *s_voice_label    = NULL;
static lv_obj_t *s_resp_door_label = NULL;
static lv_obj_t *s_resp_fan_label = NULL;
static lv_obj_t *s_resp_buzzer_label = NULL;
static lv_obj_t *s_resp_ack_label = NULL;
static lv_obj_t *s_resp_last_label = NULL;
static lv_obj_t *s_resp_top_risk_label = NULL;
static lv_obj_t *s_resp_top_door_label = NULL;
static lv_obj_t *s_resp_top_network_label = NULL;
static lv_obj_t *s_ins_temp_label = NULL;
static lv_obj_t *s_ins_hum_label = NULL;
static lv_obj_t *s_ins_co2_label = NULL;
static lv_obj_t *s_ins_tvoc_label = NULL;
static lv_obj_t *s_ins_smoke_label = NULL;
static lv_obj_t *s_ins_door_label = NULL;
static lv_obj_t *s_ins_patrol_label = NULL;
static lv_obj_t *s_ins_result_state_label = NULL;
static lv_obj_t *s_ins_result_summary_label = NULL;
static lv_obj_t *s_ins_result_evidence_label = NULL;
static lv_obj_t *s_ins_result_action_label = NULL;
static lv_obj_t *s_risk_fused_label = NULL;
static lv_obj_t *s_risk_level_label = NULL;
static lv_obj_t *s_risk_load_label = NULL;
static lv_obj_t *s_risk_temp_label = NULL;
static lv_obj_t *s_risk_co2_label = NULL;
static lv_obj_t *s_risk_smoke_label = NULL;
static lv_obj_t *s_risk_door_label = NULL;
static bool s_ui_resp_door_open = false;
static bool s_ui_resp_fan_on = false;
static bool s_ui_resp_buzzer_on = false;
static bool s_ui_resp_ack = true;
static char s_ui_resp_last[64] = "等待人工接管";
static ui_response_action_cb_t s_response_action_cb = NULL;

static void ui_manager_clear_app_live_handles(void)
{
    s_voice_page_asr = NULL;
    s_voice_page_intent = NULL;
    s_voice_page_tool = NULL;
    s_voice_page_user = NULL;
    s_voice_page_reply = NULL;
    s_voice_hold_label = NULL;

    s_resp_door_label = NULL;
    s_resp_fan_label = NULL;
    s_resp_buzzer_label = NULL;
    s_resp_ack_label = NULL;
    s_resp_last_label = NULL;
    s_resp_top_risk_label = NULL;
    s_resp_top_door_label = NULL;
    s_resp_top_network_label = NULL;

    s_ins_temp_label = NULL;
    s_ins_hum_label = NULL;
    s_ins_co2_label = NULL;
    s_ins_tvoc_label = NULL;
    s_ins_smoke_label = NULL;
    s_ins_door_label = NULL;
    s_ins_patrol_label = NULL;
    s_ins_result_state_label = NULL;
    s_ins_result_summary_label = NULL;
    s_ins_result_evidence_label = NULL;
    s_ins_result_action_label = NULL;

    s_risk_fused_label = NULL;
    s_risk_level_label = NULL;
    s_risk_load_label = NULL;
    s_risk_temp_label = NULL;
    s_risk_co2_label = NULL;
    s_risk_smoke_label = NULL;
    s_risk_door_label = NULL;
}

/* ── Async face box: detect task writes coords, preview task draws ── */
typedef struct {
    bool     visible;
    ui_face_box_state_t state;
    int      x1, y1, x2, y2;
    uint32_t src_w, src_h;
    bool     dirty;       /* set by detect, cleared by preview */
} face_box_cache_t;
static face_box_cache_t s_cached_box = {0};
static portMUX_TYPE s_face_box_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_face_toast_pending[192] = "";
static bool s_face_toast_pending_dirty = false;
static portMUX_TYPE s_face_toast_mux = portMUX_INITIALIZER_UNLOCKED;
static void face_toast_flush_locked(void);
static char s_face_pending_users[256] = "";
static int s_face_pending_count = 0;
static bool s_face_list_dirty = false;
static portMUX_TYPE s_face_list_mux = portMUX_INITIALIZER_UNLOCKED;
static void face_list_flush_locked(void);
static bool s_face_popup_visible = false;
static portMUX_TYPE s_face_popup_state_mux = portMUX_INITIALIZER_UNLOCKED;
static lv_obj_t *s_btns[BTN_COUNT] = {0};

/* ── 画面调节（tone-map）状态：idx 0=R 1=G 2=B 增益, 3=高光压制 ── */
static lv_obj_t        *s_tune_popup     = NULL;
static lv_obj_t        *s_tune_val_lbl[4] = {0};
static ui_cam_tune_cb_t s_cam_tune_cb    = NULL;
static ui_cam_tune_save_cb_t s_cam_tune_save_cb = NULL;
static int s_tune_val[4] = {
    CFG_CAM_WB_R_PCT, CFG_CAM_WB_G_PCT, CFG_CAM_WB_B_PCT, CFG_CAM_HILIGHT_PCT
};
static void on_cam_cfg_click(lv_event_t *e);   /* 齿轮按钮 → 打开调节弹窗 */

/* ══════════════════════════════════════════════════════════════════
 * Helper: rounded themed card
 * ══════════════════════════════════════════════════════════════════ */
static lv_obj_t *make_card(lv_obj_t *parent,
                            int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_bg_color(card, COLOR_SURFACE, 0);
    lv_obj_set_style_border_color(card, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 6, 0);
    lv_obj_set_style_pad_all(card, 6, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

/* Helper: card title label */
static lv_obj_t *card_title(lv_obj_t *card, const char *text)
{
    lv_obj_t *lbl = lv_label_create(card);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(lbl, &lv_font_chinese_16, 0);
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, 0, 0);
    return lbl;
}

/* Helper: card big value label */
static lv_obj_t *card_value(lv_obj_t *card, const char *text)
{
    lv_obj_t *lbl = lv_label_create(card);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(lbl, &lv_font_chinese_16, 0);
    lv_obj_align(lbl, LV_ALIGN_CENTER, 0, 4);
    return lbl;
}

/* ── Button click event handler ── */
static void on_btn_click(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    for (int i = 0; i < BTN_COUNT; i++) {
        if (btn == s_btns[i]) {
            if (i == BTN_VOICE_QUERY && s_voice_suppress_click) {
                s_voice_suppress_click = false;
                break;
            }
            ESP_LOGI(TAG, "Button clicked: %s", s_btn_names[i]);
            if (s_btn_cb) {
                s_btn_cb((ui_button_id_t)i);
            }
            break;
        }
    }
}

/* ── 自定义触摸读取回调（绕过 managed component 的 indev） ── */
static void my_touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    if (!s_touch_handle) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    uint16_t touch_x[1] = {0};
    uint16_t touch_y[1] = {0};
    uint8_t touch_cnt = 0;

    esp_err_t read_ret = esp_lcd_touch_read_data(s_touch_handle);
    if (read_ret != ESP_OK) {
        static int64_t last_err_us = 0;
        int64_t now_us = esp_timer_get_time();
        if (now_us - last_err_us > 1000000) {
            ESP_LOGW("TOUCH", "read failed: %s", esp_err_to_name(read_ret));
            last_err_us = now_us;
        }
    }
    bool pressed = esp_lcd_touch_get_coordinates(
        s_touch_handle, touch_x, touch_y, NULL, &touch_cnt, 1);

    if (pressed && touch_cnt > 0) {
        data->point.x = touch_x[0];
        data->point.y = touch_y[0];
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

/* ══════════════════════════════════════════════════════════════════
 * Dashboard layout (1024×600)
 *
 *  ┌───────────────────────────── 1024 ───────────────────────────┐
 *  │ [WiFi] LabGuardian P4    AI Lab Safety Monitor    [10:25]   │ y=0  h=40
 *  ├──────────────────────────────┬───────────────────────────────┤
 *  │                              │ TEMP  25.0C  │ CO2   400ppm  │
 *  │       CAMERA PREVIEW         │───────────────────────────────│
 *  │        640 × 360             │ HUM   60.0%  │ TVOC  0ppb    │
 *  │     [camera placeholder]     │───────────────────────────────│
 *  │                              │ SMOKE 0      │ DOOR CLOSED   │
 *  │                              │───────────────────────────────│
 *  │                              │ AI ANALYSIS                   │
 *  │                              │ "All systems normal..."       │
 *  ├──────────────────────────────┴───────────────────────────────┤
 *  │ [Generate Report] [Analyze] [Voice Query] [Scene Analysis]   │ h=50
 *  ├──────────────────────────────────────────────────────────────┤
 *  │ [OK] System ready - WiFi connected                           │ h=34
 *  └──────────────────────────────────────────────────────────────┘
 * ════════════════════════════════════════════════════════════════ */
static void create_launcher_card(lv_obj_t *parent, ui_button_id_t id,
                                 int32_t x, int32_t y,
                                 const char *icon, const char *title,
                                 const char *subtitle, lv_color_t accent)
{
    lv_obj_t *card = lv_btn_create(parent);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, 284, 128);
    lv_obj_set_style_bg_color(card, COLOR_SURFACE, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, accent, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_set_style_shadow_width(card, 14, 0);
    lv_obj_set_style_shadow_opa(card, 60, 0);
    lv_obj_set_style_shadow_color(card, lv_color_black(), 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_add_event_cb(card, on_btn_click, LV_EVENT_CLICKED, NULL);
    s_btns[id] = card;

    lv_obj_t *badge = lv_obj_create(card);
    lv_obj_set_pos(badge, 18, 22);
    lv_obj_set_size(badge, 64, 64);
    lv_obj_set_style_bg_color(badge, accent, 0);
    lv_obj_set_style_bg_opa(badge, 220, 0);
    lv_obj_set_style_border_width(badge, 0, 0);
    lv_obj_set_style_radius(badge, 12, 0);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ic = lv_label_create(badge);
    lv_label_set_text(ic, icon);
    lv_obj_set_style_text_color(ic, lv_color_white(), 0);
    lv_obj_set_style_text_font(ic, &lv_font_montserrat_24, 0);
    lv_obj_center(ic);

    lv_obj_t *t = lv_label_create(card);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_color(t, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(t, &lv_font_chinese_16, 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 98, 28);

    lv_obj_t *s = lv_label_create(card);
    lv_label_set_text(s, subtitle);
    lv_obj_set_style_text_color(s, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(s, &lv_font_chinese_16, 0);
    lv_obj_align(s, LV_ALIGN_TOP_LEFT, 98, 64);
}

static void create_dashboard(void)
{
    lv_obj_t *scr = lv_display_get_screen_active(s_display);
    lv_obj_set_style_bg_color(scr, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *top = lv_obj_create(scr);
    lv_obj_set_pos(top, 0, 0);
    lv_obj_set_size(top, 1024, 54);
    lv_obj_set_style_bg_color(top, COLOR_TITLE_BG, 0);
    lv_obj_set_style_border_width(top, 0, 0);
    lv_obj_set_style_radius(top, 0, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *brand = lv_label_create(top);
    lv_label_set_text(brand, "LabGuardian P4");
    lv_obj_set_style_text_color(brand, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(brand, &lv_font_montserrat_20, 0);
    lv_obj_align(brand, LV_ALIGN_LEFT_MID, 18, 0);

    s_alert_bar = lv_obj_create(top);
    lv_obj_set_size(s_alert_bar, 250, 34);
    lv_obj_align(s_alert_bar, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_alert_bar, COLOR_SUCCESS, 0);
    lv_obj_set_style_border_width(s_alert_bar, 0, 0);
    lv_obj_set_style_radius(s_alert_bar, 17, 0);
    lv_obj_remove_flag(s_alert_bar, LV_OBJ_FLAG_SCROLLABLE);

    s_label_alert = lv_label_create(s_alert_bar);
    lv_label_set_text(s_label_alert, "正常，风险低");
    lv_obj_set_style_text_color(s_label_alert, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_label_alert, &lv_font_chinese_16, 0);
    lv_obj_center(s_label_alert);

    s_label_wifi = lv_label_create(top);
    lv_label_set_text(s_label_wifi, LV_SYMBOL_WIFI " 离线");
    lv_obj_set_style_text_color(s_label_wifi, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(s_label_wifi, &lv_font_chinese_16, 0);
    lv_obj_align(s_label_wifi, LV_ALIGN_RIGHT_MID, -18, 0);

    lv_obj_t *hero = lv_label_create(scr);
    lv_label_set_text(hero, "实验室安全中控");
    lv_obj_set_style_text_color(hero, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(hero, &lv_font_chinese_20, 0);
    lv_obj_align(hero, LV_ALIGN_TOP_LEFT, 62, 66);

    lv_obj_t *tagline = lv_label_create(scr);
    lv_label_set_text(tagline, "P4 边缘大脑，多源融合，语音交互，证据闭环");
    lv_obj_set_style_text_color(tagline, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(tagline, &lv_font_chinese_16, 0);
    lv_obj_align(tagline, LV_ALIGN_TOP_LEFT, 62, 98);

    s_home_decision = lv_label_create(scr);
    lv_label_set_text(s_home_decision, "当前结论：系统待采样，等待传感器与视觉证据。");
    lv_obj_set_style_text_color(s_home_decision, COLOR_ACCENT, 0);
    lv_obj_set_style_text_font(s_home_decision, &lv_font_chinese_16, 0);
    lv_obj_set_width(s_home_decision, 520);
    lv_label_set_long_mode(s_home_decision, LV_LABEL_LONG_DOT);
    lv_obj_align(s_home_decision, LV_ALIGN_TOP_LEFT, 442, 74);

    lv_obj_t *status = lv_obj_create(scr);
    lv_obj_set_pos(status, 62, 126);
    lv_obj_set_size(status, 900, 72);
    lv_obj_set_style_bg_color(status, COLOR_TITLE_BG, 0);
    lv_obj_set_style_bg_opa(status, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(status, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(status, 1, 0);
    lv_obj_set_style_radius(status, 14, 0);
    lv_obj_set_style_pad_all(status, 0, 0);
    lv_obj_remove_flag(status, LV_OBJ_FLAG_SCROLLABLE);

    s_home_risk = lv_label_create(status);
    lv_label_set_text(s_home_risk, "风险待采样");
    lv_obj_set_pos(s_home_risk, 22, 19);
    lv_obj_set_width(s_home_risk, 240);
    lv_obj_set_style_text_font(s_home_risk, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(s_home_risk, COLOR_WARNING, 0);
    s_home_env = lv_label_create(status);
    lv_label_set_text(s_home_env, "环境待采样");
    lv_obj_set_pos(s_home_env, 334, 19);
    lv_obj_set_width(s_home_env, 220);
    lv_obj_set_style_text_font(s_home_env, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(s_home_env, COLOR_ACCENT, 0);
    s_home_patrol = lv_label_create(status);
    lv_label_set_text(s_home_patrol, "现场状态：待采样");
    lv_obj_set_pos(s_home_patrol, 654, 19);
    lv_obj_set_width(s_home_patrol, 190);
    lv_obj_set_style_text_font(s_home_patrol, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(s_home_patrol, COLOR_PRIMARY, 0);

    const int32_t x0 = 62, x1 = 370, x2 = 678;
    const int32_t y0 = 218, y1 = 362;
    create_launcher_card(scr, BTN_FACE_ID, x0, y0, "ID", "身份准入", "人脸识别与门禁", COLOR_PRIMARY);
    create_launcher_card(scr, BTN_INSPECTION, x1, y0, "AI", "智能巡检", "K230边缘巡检", COLOR_ACCENT);
    create_launcher_card(scr, BTN_RISK_MIND, x2, y0, "R", "风险大脑", "融合计算解释", COLOR_WARNING);
    create_launcher_card(scr, BTN_BRIEFING, x0, y1, "B", "安全简报", "事件日报留痕", lv_color_hex(0x8e44ad));
    create_launcher_card(scr, BTN_WEB_CONSOLE, x1, y1, "W", "远程后台", "扫码监管控制", lv_color_hex(0x16a085));
    create_launcher_card(scr, BTN_RESPONSE_CENTER, x2, y1, "!", "处置中心", "门禁风扇蜂鸣", COLOR_DANGER);

    lv_obj_t *voice = lv_btn_create(scr);
    lv_obj_set_pos(voice, 62, 518);
    lv_obj_set_size(voice, 900, 54);
    lv_obj_set_style_bg_color(voice, COLOR_TITLE_BG, 0);
    lv_obj_set_style_border_color(voice, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(voice, 1, 0);
    lv_obj_set_style_radius(voice, 10, 0);
    lv_obj_add_event_cb(voice, on_btn_click, LV_EVENT_CLICKED, NULL);
    s_btns[BTN_VOICE_QUERY] = voice;

    lv_obj_t *mic = lv_label_create(voice);
    lv_label_set_text(mic, "MIC READY，长按说话：实验辅导、状态查询、开始巡检、生成简报");
    lv_obj_set_style_text_color(mic, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(mic, &lv_font_chinese_16, 0);
    lv_obj_center(mic);
}

esp_err_t ui_manager_init(void)
{
    /* ── GPIO 27: LCD reset ── */
    gpio_config_t gpio_rst_cfg = {
        .pin_bit_mask = (1ULL << 27),
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&gpio_rst_cfg);
    gpio_set_level(27, 1);
    vTaskDelay(pdMS_TO_TICKS(10));

    /* ── DSI bus (2 lanes, 900 Mbps) ── */
    esp_lcd_dsi_bus_config_t bus_cfg = EK79007_PANEL_BUS_DSI_2CH_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &s_dsi_bus), TAG, "dsi bus fail");

    /* ── DBI (command) interface ── */
    esp_lcd_dbi_io_config_t dbi_cfg = EK79007_PANEL_IO_DBI_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(s_dsi_bus, &dbi_cfg, &s_dbi_io), TAG, "dbi io fail");

    /* ── DPI (pixel) panel ── */
    esp_lcd_dpi_panel_config_t dpi_cfg = EK79007_1024_600_PANEL_60HZ_CONFIG(LCD_COLOR_PIXEL_FORMAT_RGB565);
    dpi_cfg.num_fbs = 2;   /* 双缓冲消除画面撕裂 */

    ek79007_vendor_config_t vendor_cfg = {
        .mipi_config = {
            .dsi_bus    = s_dsi_bus,
            .dpi_config = &dpi_cfg,
            .lane_num   = 2,
        },
    };
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = -1,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config  = &vendor_cfg,
    };
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_ek79007(s_dbi_io, &panel_cfg, &s_panel),
        TAG, "panel new fail");

    /* ── Hardware reset ── */
    gpio_set_level(27, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(27, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset fail");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init fail");

    /* ── LVGL port ── */
    lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    /* Match ESP-WHO's P4 topology: display/fetch on Core0, inference on
     * Core1.  Keeping LVGL's full-frame RGB565 blend on Core1 starved the
     * face detector for roughly 700 ms per frame. */
    lvgl_cfg.task_priority   = 4;
    lvgl_cfg.task_stack      = 8192;
    lvgl_cfg.task_affinity   = 0;
    lvgl_cfg.timer_period_ms = 5;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "lvgl port init fail");

    lvgl_port_display_cfg_t disp_cfg = {
        .io_handle     = s_dbi_io,
        .panel_handle  = s_panel,
        .buffer_size   = 1024 * 600,     /* 全屏缓冲：一帧一次flush，不拆分，画面完整 */
        .double_buffer = false,          /* LVGL双缓冲在DSI下有bug会蓝屏，关掉 */
        .hres          = 1024,
        .vres          = 600,
        .monochrome    = false,
        .color_format  = LV_COLOR_FORMAT_RGB565,
        .flags = { .buff_spiram = 1 },
    };
    lvgl_port_display_dsi_cfg_t dsi_disp_cfg = {0};
    s_display = lvgl_port_add_disp_dsi(&disp_cfg, &dsi_disp_cfg);
    if (s_display == NULL) {
        ESP_LOGE(TAG, "lvgl_port_add_disp_dsi failed");
        return ESP_FAIL;
    }

    /* ── Build dashboard ── */
    if (lvgl_port_lock(0)) {
        create_dashboard();
        lvgl_port_unlock();
    }

    /* ── Backlight ON ── */
    gpio_config_t gpio_bl_cfg = {
        .pin_bit_mask = (1ULL << 26),
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&gpio_bl_cfg);
    gpio_set_level(26, 1);

    /* ── GT911 Touch (共享 I2C_NUM_0，与相机 SCCB 同一总线) ── */
    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port    = I2C_NUM_0,
        .sda_io_num  = CFG_TOUCH_I2C_SDA_GPIO,
        .scl_io_num  = CFG_TOUCH_I2C_SCL_GPIO,
        .clk_source  = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    /* 频率 ≤ 400 KHz 满足 GT911 要求；相机 SCCB 随后复用同一总线 */
    esp_err_t touch_ret = i2c_new_master_bus(&i2c_cfg, &s_shared_i2c_bus);
    if (touch_ret == ESP_OK) {
        esp_lcd_touch_handle_t touch = NULL;
        esp_lcd_panel_io_handle_t tp_io_handle = NULL;
        const uint8_t gt911_addrs[] = {
            ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS,          /* 0x5D: 当前板卡实测地址 */
            ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP,   /* 0x14: 兼容其他 INT 电平配置 */
        };

        vTaskDelay(pdMS_TO_TICKS(120));
        touch_ret = ESP_FAIL;  /* 复位：i2c_new_master_bus 的 ESP_OK 会跳过循环 */
        for (int addr_idx = 0; addr_idx < 2 && touch_ret != ESP_OK; addr_idx++) {
            esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
            tp_io_config.dev_addr = gt911_addrs[addr_idx];

            touch_ret = esp_lcd_new_panel_io_i2c(s_shared_i2c_bus, &tp_io_config, &tp_io_handle);
            if (touch_ret != ESP_OK) {
                ESP_LOGW(TAG, "Touch I2C IO init failed at addr 0x%02x: %s",
                         gt911_addrs[addr_idx], esp_err_to_name(touch_ret));
                continue;
            }

            esp_lcd_touch_io_gt911_config_t gt911_drv_data = {
                .dev_addr = gt911_addrs[addr_idx],
            };
            esp_lcd_touch_config_t touch_cfg = {
                .x_max = 1024,
                .y_max = 600,
                .rst_gpio_num = CFG_TOUCH_RST_GPIO,
                .int_gpio_num = CFG_TOUCH_INT_GPIO,
                .levels = { .reset = 0, .interrupt = 0 },
                .flags = { .swap_xy = 0, .mirror_x = 1, .mirror_y = 1 },
                .driver_data = &gt911_drv_data,
            };

            ESP_LOGI(TAG, "Trying GT911 at I2C addr 0x%02x", gt911_addrs[addr_idx]);
            touch_ret = esp_lcd_touch_new_i2c_gt911(tp_io_handle, &touch_cfg, &touch);
            if (touch_ret == ESP_OK) {
                break;
            }
            ESP_LOGW(TAG, "GT911 init failed at addr 0x%02x: %s",
                     gt911_addrs[addr_idx], esp_err_to_name(touch_ret));
            esp_lcd_panel_io_del(tp_io_handle);
            tp_io_handle = NULL;
            vTaskDelay(pdMS_TO_TICKS(180));
        }
        if (touch_ret == ESP_OK && touch != NULL) {
            s_touch_handle = touch;  /* 保存句柄用于自定义 read_cb */

            /* 直接注册 LVGL 输入设备，用 my_touch_read_cb 轮询 I2C */
            lv_indev_t *indev = lv_indev_create();
            if (indev) {
                lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
                lv_indev_set_read_cb(indev, my_touch_read_cb);
                lv_indev_set_disp(indev, s_display);
                if (lvgl_port_lock(100)) {
                    lv_indev_set_long_press_time(indev, 600);
                    lvgl_port_unlock();
                }
                ESP_LOGI(TAG, "Touch indev registered with custom my_touch_read_cb");
            } else {
                ESP_LOGW(TAG, "lv_indev_create() failed - touch disabled");
            }

            ESP_LOGI(TAG, "GT911 touch initialized (I2C_0: SDA=%d SCL=%d INT=%d RST=%d)",
                     CFG_TOUCH_I2C_SDA_GPIO, CFG_TOUCH_I2C_SCL_GPIO,
                     CFG_TOUCH_INT_GPIO, CFG_TOUCH_RST_GPIO);
        } else {
            ESP_LOGW(TAG, "GT911 not found on I2C_0 (err=%d) — touch disabled", touch_ret);
        }
    } else {
        ESP_LOGW(TAG, "Touch I2C bus init failed (err=%d) — touch disabled", touch_ret);
        s_shared_i2c_bus = NULL;
    }

    ESP_LOGI(TAG, "ui init ok — dashboard live on 1024x600");
    return ESP_OK;
}

void ui_manager_tick(void)
{
    bool toast_pending;
    bool list_pending;
    const bool face_visible = ui_manager_is_face_popup_visible();
    portENTER_CRITICAL(&s_face_toast_mux);
    toast_pending = s_face_toast_pending_dirty && face_visible;
    portEXIT_CRITICAL(&s_face_toast_mux);
    portENTER_CRITICAL(&s_face_list_mux);
    list_pending = s_face_list_dirty && face_visible;
    portEXIT_CRITICAL(&s_face_list_mux);
    if ((toast_pending || list_pending) && lvgl_port_lock(0)) {
        /* Covers startup/error text even when the camera has not produced a
         * frame yet.  The helper is safe when the face page was just closed. */
        face_list_flush_locked();
        face_toast_flush_locked();
        lvgl_port_unlock();
    }
}

static bool ui_sensor_has_live_data(const sensor_data_t *data)
{
    if (!data) return false;
    return data->temperature > 0.1f ||
           data->humidity > 0.1f ||
           data->co2_ppm > 0 ||
           data->tvoc_ppb > 0 ||
           data->smoke_raw > 0 ||
           data->door_open ||
           data->temp_alarm ||
           data->gas_alarm ||
           data->smoke_alarm;
}

static lv_color_t ok_warn_color(bool bad);

static void ui_manager_refresh_inspection_page_locked(const sensor_data_t *data)
{
    if (!data) return;
    if (!s_app_panel) {
        ui_manager_clear_app_live_handles();
        return;
    }

    char buf[40];

    if (s_ins_temp_label) {
        snprintf(buf, sizeof(buf), "%.1f", (double)data->temperature);
        lv_label_set_text(s_ins_temp_label, buf);
        lv_obj_set_style_text_color(s_ins_temp_label, ok_warn_color(data->temp_alarm), 0);
    }
    if (s_ins_hum_label) {
        snprintf(buf, sizeof(buf), "%.1f", (double)data->humidity);
        lv_label_set_text(s_ins_hum_label, buf);
    }
    if (s_ins_co2_label) {
        snprintf(buf, sizeof(buf), "%u", data->co2_ppm);
        lv_label_set_text(s_ins_co2_label, buf);
        lv_obj_set_style_text_color(s_ins_co2_label, ok_warn_color(data->gas_alarm), 0);
    }
    if (s_ins_tvoc_label) {
        snprintf(buf, sizeof(buf), "%u", data->tvoc_ppb);
        lv_label_set_text(s_ins_tvoc_label, buf);
        lv_obj_set_style_text_color(s_ins_tvoc_label, ok_warn_color(data->gas_alarm), 0);
    }
    if (s_ins_smoke_label) {
        snprintf(buf, sizeof(buf), "%u", data->smoke_raw);
        lv_label_set_text(s_ins_smoke_label, buf);
        lv_obj_set_style_text_color(s_ins_smoke_label, ok_warn_color(data->smoke_alarm), 0);
    }
    if (s_ins_door_label) {
        lv_label_set_text(s_ins_door_label, data->door_open ? "开启" : "关闭");
    }
    if (s_ins_patrol_label) {
        snprintf(buf, sizeof(buf), "%d次 / 异常%d", s_ui_patrols, s_ui_vision_abnormal);
        lv_label_set_text(s_ins_patrol_label, buf);
    }

    if (s_risk_temp_label) {
        snprintf(buf, sizeof(buf), "%.1f", (double)data->temperature);
        lv_label_set_text(s_risk_temp_label, buf);
        lv_obj_set_style_text_color(s_risk_temp_label, ok_warn_color(data->temp_alarm), 0);
    }
    if (s_risk_co2_label) {
        snprintf(buf, sizeof(buf), "%u", data->co2_ppm);
        lv_label_set_text(s_risk_co2_label, buf);
        lv_obj_set_style_text_color(s_risk_co2_label, ok_warn_color(data->gas_alarm), 0);
    }
    if (s_risk_smoke_label) {
        snprintf(buf, sizeof(buf), "%u", data->smoke_raw);
        lv_label_set_text(s_risk_smoke_label, buf);
        lv_obj_set_style_text_color(s_risk_smoke_label, ok_warn_color(data->smoke_alarm), 0);
    }
    if (s_risk_door_label) {
        lv_label_set_text(s_risk_door_label, data->door_open ? "开启" : "关闭");
    }
}

/* ── Sensor data refresh ── */
void ui_manager_update_dashboard(const sensor_data_t *data)
{
    if (!data || !s_display) return;
    if (!lvgl_port_lock(200)) return;

    s_last_ui_sensor = *data;
    s_have_ui_sensor = true;
    ui_manager_refresh_inspection_page_locked(data);

    if (s_label_temp) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%.1f C", (double)data->temperature);
        lv_label_set_text(s_label_temp, buf);
    }
    if (s_label_humidity) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%.1f %%", (double)data->humidity);
        lv_label_set_text(s_label_humidity, buf);
    }
    if (s_label_co2)
        {
            char buf[16];
            snprintf(buf, sizeof(buf), "%u ppm", data->co2_ppm);
            lv_label_set_text(s_label_co2, buf);
        }
    if (s_label_tvoc)
        {
            char buf[16];
            snprintf(buf, sizeof(buf), "%u ppb", data->tvoc_ppb);
            lv_label_set_text(s_label_tvoc, buf);
        }
    if (s_label_smoke)
        {
            char buf[16];
            snprintf(buf, sizeof(buf), "%u", data->smoke_raw);
            lv_label_set_text(s_label_smoke, buf);
        }
    if (s_label_door)
        lv_label_set_text(s_label_door, data->door_open ? "OPEN" : "CLOSED");
    s_ui_resp_door_open = data->door_open;
    if (s_resp_top_door_label)
        lv_label_set_text(s_resp_top_door_label, data->door_open ? "开启" : "关闭");
    if (s_resp_door_label)
        lv_label_set_text(s_resp_door_label, data->door_open ? "开启" : "关闭");

    if (s_home_env) {
        if (ui_sensor_has_live_data(data)) {
            const char *env_text = data->smoke_alarm ? "环境：烟雾异常" :
                                   data->gas_alarm ? "环境：气体异常" :
                                   data->temp_alarm ? "环境：温度异常" :
                                   "环境：状态正常";
            lv_label_set_text(s_home_env, env_text);
            lv_obj_set_style_text_color(s_home_env,
                                        (data->temp_alarm || data->gas_alarm || data->smoke_alarm) ? COLOR_WARNING : COLOR_ACCENT,
                                        0);
        } else {
            lv_label_set_text(s_home_env, "传感器未接入");
            lv_obj_set_style_text_color(s_home_env, COLOR_MUTED, 0);
        }
    }
    if (s_home_decision) {
        const bool abnormal = data->temp_alarm || data->gas_alarm || data->smoke_alarm || data->door_open;
        if (!ui_sensor_has_live_data(data)) {
            lv_label_set_text(s_home_decision, "当前结论：传感器未接入，风险大脑等待有效证据。");
            lv_obj_set_style_text_color(s_home_decision, COLOR_MUTED, 0);
        } else if (abnormal) {
            lv_label_set_text(s_home_decision, "当前结论：存在现场异常，建议进入风险大脑查看证据并执行处置。");
            lv_obj_set_style_text_color(s_home_decision, COLOR_WARNING, 0);
        } else {
            lv_label_set_text(s_home_decision, "当前结论：环境处于受控状态，系统持续采样并等待巡检证据。");
            lv_obj_set_style_text_color(s_home_decision, COLOR_ACCENT, 0);
        }
    }

    lvgl_port_unlock();
}

/* 即时刷新门禁卡（开/锁门时立即调用） */
void ui_manager_set_door(bool open)
{
    if (!s_label_door) return;
    if (!lvgl_port_lock(200)) return;
    lv_label_set_text(s_label_door, open ? "OPEN" : "CLOSED");
    lvgl_port_unlock();
}

/* ── WiFi status indicator ── */
void ui_manager_set_wifi_status(bool connected, const char *ip)
{
    if (!s_label_wifi) return;
    if (!lvgl_port_lock(200)) return;

    if (connected && ip) {
        lv_label_set_text_fmt(s_label_wifi, LV_SYMBOL_WIFI " %s", ip);
        lv_obj_set_style_text_color(s_label_wifi, COLOR_SUCCESS, 0);
    } else {
        lv_label_set_text(s_label_wifi, LV_SYMBOL_WIFI " 离线");
        lv_obj_set_style_text_color(s_label_wifi, COLOR_MUTED, 0);
    }
    lvgl_port_unlock();
}

/* ── Camera preview: update placeholder or show last JPEG ── */
void ui_manager_update_camera_preview(const uint8_t *jpeg, size_t len)
{
    if (!s_camera_preview || !s_label_camera_status) return;
    if (!lvgl_port_lock(200)) return;

    if (jpeg && len > 0) {
        lv_label_set_text_fmt(s_label_camera_status,
            "Camera active\n%d bytes/frame", (int)len);
        lv_obj_set_style_text_color(s_label_camera_status, COLOR_SUCCESS, 0);
    }
    lvgl_port_unlock();
}

/* ── Camera RGB565 image direct display ─────────────────────────── */
static void face_box_flush(void);  /* forward — defined below */

bool ui_manager_update_camera_image(uint32_t iw, uint32_t ih,
                                    const uint8_t *data, size_t len)
{
    if ((!s_camera_img || !s_camera_preview) && !s_face_popup_img) return false;
    if (!data || len == 0) return false;

    size_t need = iw * ih * 2;  /* RGB565 = 2 BPP */
    if (len < need) {
        ESP_LOGW(TAG, "Camera image too small: got %u need %u",
                 (unsigned)len, (unsigned)need);
        return false;
    }

    /* A zero-timeout lock silently dropped many otherwise valid frames while
     * LVGL was flushing the previous one.  Five milliseconds keeps latency
     * bounded while allowing the common short critical section to finish. */
    if (!lvgl_port_lock(5)) return false;

    /* (Re)allocate display buffer if dimensions changed */
    if (!s_camera_img_buf || iw != s_camera_img_w || ih != s_camera_img_h) {
        if (s_camera_img_buf) {
            heap_caps_free(s_camera_img_buf);
            s_camera_img_buf = NULL;
        }
        s_camera_img_buf = heap_caps_malloc(need,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_camera_img_buf) {
            ESP_LOGE(TAG, "Failed to alloc camera image buf (%u bytes)",
                     (unsigned)need);
            lvgl_port_unlock();
            return false;
        }
        s_camera_img_w = iw;
        s_camera_img_h = ih;

        s_camera_img_dsc.header.w = iw;
        s_camera_img_dsc.header.h = ih;
        s_camera_img_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_camera_img_dsc.data = s_camera_img_buf;
        s_camera_img_dsc.data_size = need;

        ESP_LOGI(TAG, "Camera image buf alloc: %ux%u (%u bytes)",
                 (unsigned)iw, (unsigned)ih, (unsigned)need);
    }

    /* Copy into display buffer and invalidate for redraw */
    memcpy(s_camera_img_buf, data, need);
    bool popup_visible = (s_face_popup_img && ui_manager_is_face_popup_visible());
    if (!s_camera_img_active) {
        if (s_camera_img) lv_image_set_src(s_camera_img, &s_camera_img_dsc);
        if (s_face_popup_img) lv_image_set_src(s_face_popup_img, &s_camera_img_dsc);
        s_camera_img_active = true;
    } else {
        if (popup_visible) {
            lv_obj_invalidate(s_face_popup_img);
        } else if (s_camera_img) {
            lv_obj_invalidate(s_camera_img);
        }
    }

    /* Size image to fill preview area — only when container resizes */
    if (s_camera_img && s_camera_preview) {
        int32_t pw = lv_obj_get_width(s_camera_preview) - 8;
        int32_t ph = lv_obj_get_height(s_camera_preview) - 24;
        if (pw < 32) pw = 640;
        if (ph < 32) ph = 340;
        if (pw != s_cached_preview_w || ph != s_cached_preview_h) {
            s_cached_preview_w = pw;
            s_cached_preview_h = ph;
            lv_obj_set_size(s_camera_img, pw, ph);
            lv_obj_align(s_camera_img, LV_ALIGN_CENTER, 0, 0);
        }
    }

    /* Hide status text, show image (first frame only) */
    if (s_label_camera_status && s_camera_img &&
        lv_obj_has_flag(s_label_camera_status, LV_OBJ_FLAG_HIDDEN) == false) {
        lv_obj_add_flag(s_label_camera_status, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_camera_img, LV_OBJ_FLAG_HIDDEN);
    }
    if (popup_visible) {
        lv_obj_remove_flag(s_face_popup_img, LV_OBJ_FLAG_HIDDEN);
    }

    /* Draw any pending face box (detect task writes, preview task draws) */
    face_box_flush();
    face_list_flush_locked();
    face_toast_flush_locked();

    lvgl_port_unlock();
    return true;
}

/* ── Async face box: detect publishes a coherent snapshot; preview draws ── */
static lv_color_t face_box_color(ui_face_box_state_t state)
{
    switch (state) {
    case UI_FACE_BOX_AUTHORIZED: return COLOR_SUCCESS;
    case UI_FACE_BOX_REJECTED:   return COLOR_DANGER;
    case UI_FACE_BOX_PENDING:
    default:                     return COLOR_WARNING;
    }
}

void ui_manager_show_face_box(bool visible, ui_face_box_state_t state,
                              int x1, int y1, int x2, int y2,
                              uint32_t src_w, uint32_t src_h)
{
    /* Publish one coherent snapshot across the two P4 cores.  A detector that
     * finishes after the page closes must not seed a stale box for next open. */
    portENTER_CRITICAL(&s_face_popup_state_mux);
    if (!s_face_popup_visible) {
        portEXIT_CRITICAL(&s_face_popup_state_mux);
        return;
    }
    portENTER_CRITICAL(&s_face_box_mux);
    s_cached_box.visible    = visible;
    s_cached_box.state      = state;
    s_cached_box.x1 = x1; s_cached_box.y1 = y1;
    s_cached_box.x2 = x2; s_cached_box.y2 = y2;
    s_cached_box.src_w = src_w; s_cached_box.src_h = src_h;
    s_cached_box.dirty = true;
    portEXIT_CRITICAL(&s_face_box_mux);
    portEXIT_CRITICAL(&s_face_popup_state_mux);
}

/* Called from ui_manager_update_camera_image (lock already held) */
static void face_box_flush(void)
{
    if ((!s_face_box || !s_camera_preview) && (!s_face_popup_box || !s_face_popup_camera)) return;
    face_box_cache_t box;
    portENTER_CRITICAL(&s_face_box_mux);
    if (!s_cached_box.dirty) {
        portEXIT_CRITICAL(&s_face_box_mux);
        return;
    }
    box = s_cached_box;
    s_cached_box.dirty = false;
    portEXIT_CRITICAL(&s_face_box_mux);

    if (!box.visible || box.src_w == 0 ||
        box.src_h == 0 || box.x2 <= box.x1 ||
        box.y2 <= box.y1) {
        if (s_face_box) lv_obj_add_flag(s_face_box, LV_OBJ_FLAG_HIDDEN);
        if (s_face_popup_box) lv_obj_add_flag(s_face_popup_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    const uint32_t sw = box.src_w, sh = box.src_h;

    if (s_face_box && s_camera_preview) {
        int32_t pw = lv_obj_get_width(s_camera_preview) - 8;
        int32_t ph = lv_obj_get_height(s_camera_preview) - 24;
        if (pw < 32) pw = 640;
        if (ph < 32) ph = 340;

        float scale = LV_MIN((float)pw / (float)sw, (float)ph / (float)sh);
        int32_t draw_w = (int32_t)(sw * scale);
        int32_t draw_h = (int32_t)(sh * scale);
        int32_t off_x = (pw - draw_w) / 2;
        int32_t off_y = (ph - draw_h) / 2;

        int32_t bx = off_x + (int32_t)(box.x1 * scale);
        int32_t by = off_y + (int32_t)(box.y1 * scale);
        int32_t bw = (int32_t)((box.x2 - box.x1) * scale);
        int32_t bh = (int32_t)((box.y2 - box.y1) * scale);
        if (bw < 12) bw = 12;
        if (bh < 12) bh = 12;

        lv_obj_set_style_border_color(s_face_box,
            face_box_color(box.state), 0);
        lv_obj_set_style_border_width(s_face_box, 4, 0);
        lv_obj_set_pos(s_face_box, bx + 4, by + 20);
        lv_obj_set_size(s_face_box, bw, bh);
        lv_obj_move_foreground(s_face_box);
        lv_obj_remove_flag(s_face_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(s_face_box);
    }

    if (s_face_popup_box && s_face_popup_img) {
        /* The popup image uses LV_IMAGE_ALIGN_COVER. Use the same cover
         * transform here so the rectangle tracks the visible video. */
        int32_t fpw = lv_obj_get_width(s_face_popup_img);
        int32_t fph = lv_obj_get_height(s_face_popup_img);
        if (fpw < 32) fpw = (int32_t)sw;
        if (fph < 32) fph = (int32_t)sh;
        float fsx = (float)fpw / (float)sw;
        float fsy = (float)fph / (float)sh;
        float fscale = fsx > fsy ? fsx : fsy;
        int32_t fdraw_w = (int32_t)(sw * fscale);
        int32_t fdraw_h = (int32_t)(sh * fscale);
        int32_t foff_x = (fpw - fdraw_w) / 2;
        int32_t foff_y = (fph - fdraw_h) / 2;
        int32_t fbx = foff_x + (int32_t)(box.x1 * fscale);
        int32_t fby = foff_y + (int32_t)(box.y1 * fscale);
        int32_t fbw = (int32_t)((box.x2 - box.x1) * fscale);
        int32_t fbh = (int32_t)((box.y2 - box.y1) * fscale);
        if (fbw < 12) fbw = 12;
        if (fbh < 12) fbh = 12;

        lv_obj_set_style_border_color(s_face_popup_box,
            face_box_color(box.state), 0);
        lv_obj_set_pos(s_face_popup_box, fbx, fby);
        lv_obj_set_size(s_face_popup_box, fbw, fbh);
        lv_obj_move_foreground(s_face_popup_box);
        lv_obj_remove_flag(s_face_popup_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(s_face_popup_box);
    }
}

/* ── Alert banner ── */
void ui_manager_show_alert(ui_alert_level_t level, const char *msg)
{
    if (!s_alert_bar || !s_label_alert || !msg) return;
    if (!lvgl_port_lock(200)) return;

    const char *prefix;
    lv_color_t  bg;
    switch (level) {
        case UI_ALERT_DANGER:
            bg = COLOR_DANGER;  prefix = "[!!!]"; break;
        case UI_ALERT_WARNING:
            bg = COLOR_WARNING; prefix = "[!]";   break;
        default:
            bg = COLOR_SUCCESS; prefix = "[OK]";  break;
    }
    lv_obj_set_style_bg_color(s_alert_bar, bg, 0);
    lv_label_set_text_fmt(s_label_alert, "%s  %s", prefix, msg);
    lvgl_port_unlock();
}

/* ── Face recognition result ── */
void ui_manager_show_face_result(bool authorized, const char *name)
{
    if (!s_label_face && !s_face_popup_status) return;
    if (!lvgl_port_lock(200)) return;

    if (authorized) {
        if (s_label_face) {
            lv_obj_set_style_text_color(s_label_face, COLOR_SUCCESS, 0);
            lv_label_set_text_fmt(s_label_face, "已通过：%s", name ? name : "");
        }
        if (s_face_popup_status) {
            lv_obj_set_style_text_color(s_face_popup_status, COLOR_SUCCESS, 0);
            lv_label_set_text_fmt(s_face_popup_status, "已通过：%s", name ? name : "");
        }
    } else {
        if (s_label_face) {
            lv_obj_set_style_text_color(s_label_face, COLOR_DANGER, 0);
            lv_label_set_text(s_label_face, "未授权，拒绝进入");
        }
        if (s_face_popup_status) {
            lv_obj_set_style_text_color(s_face_popup_status, COLOR_DANGER, 0);
            lv_label_set_text(s_face_popup_status, "未授权，拒绝进入");
        }
    }
    lvgl_port_unlock();
}

/* ── LLM suggestion ── */
void ui_manager_show_llm_suggestion(const char *text)
{
    if (!s_label_status || !text) return;
    if (!lvgl_port_lock(200)) return;
    lv_label_set_text(s_label_status, text);
    lvgl_port_unlock();
}

static void app_panel_close(lv_event_t *e)
{
    (void)e;
    if (!s_app_panel) return;
    if (s_voice_active) {
        s_voice_active = false;
        s_voice_suppress_click = false;
        if (s_voice_cancel_cb) s_voice_cancel_cb();
    }
    lv_obj_del(s_app_panel);
    s_app_panel = NULL;
    ui_manager_clear_app_live_handles();
}

static lv_obj_t *app_card(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
                          lv_color_t bg, lv_color_t border, int32_t border_w)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, bg, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(obj, border, 0);
    lv_obj_set_style_border_width(obj, border_w, 0);
    lv_obj_set_style_radius(obj, 18, 0);
    lv_obj_set_style_pad_all(obj, 14, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *app_label(lv_obj_t *parent, const char *text, int32_t x, int32_t y, int32_t w,
                           const lv_font_t *font, lv_color_t color, bool wrap)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text ? text : "");
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, w);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_long_mode(label, wrap ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
    return label;
}

static void app_chip(lv_obj_t *parent, const char *text, int32_t x, int32_t y,
                     lv_color_t color)
{
    lv_obj_t *chip = lv_obj_create(parent);
    lv_obj_set_pos(chip, x, y);
    lv_obj_set_size(chip, 112, 30);
    lv_obj_set_style_bg_color(chip, color, 0);
    lv_obj_set_style_bg_opa(chip, 70, 0);
    lv_obj_set_style_border_color(chip, color, 0);
    lv_obj_set_style_border_width(chip, 1, 0);
    lv_obj_set_style_radius(chip, 15, 0);
    lv_obj_set_style_pad_all(chip, 0, 0);
    lv_obj_remove_flag(chip, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *l = lv_label_create(chip);
    lv_label_set_text(l, text ? text : "");
    lv_obj_set_style_text_font(l, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(l, COLOR_TEXT, 0);
    lv_obj_center(l);
}

static void on_app_action_click(lv_event_t *e)
{
    ui_button_id_t id = (ui_button_id_t)(intptr_t)lv_event_get_user_data(e);
    if (s_btn_cb) {
        s_btn_cb(id);
    }
}

static void app_action_btn(lv_obj_t *parent, const char *text, int32_t x, int32_t y,
                           int32_t w, lv_color_t color, ui_button_id_t id)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, 42);
    lv_obj_set_style_bg_color(btn, color, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 21, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, on_app_action_click, LV_EVENT_CLICKED, (void *)(intptr_t)id);

    lv_obj_t *l = lv_label_create(btn);
    lv_label_set_text(l, text ? text : "");
    lv_obj_set_style_text_font(l, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_center(l);
}

static void app_voice_press_start(lv_event_t *e);
static void app_voice_press_stop(lv_event_t *e);
static void app_voice_toggle(lv_event_t *e);

static void app_voice_hold_btn(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, COLOR_PRIMARY, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, h / 2, 0);
    lv_obj_set_style_border_color(btn, COLOR_ACCENT, 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_add_event_cb(btn, app_voice_toggle, LV_EVENT_CLICKED, NULL);

    lv_obj_t *l = lv_label_create(btn);
    lv_label_set_text(l, "点按开始");
    lv_obj_set_style_text_font(l, &lv_font_chinese_20, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_center(l);
    s_voice_hold_label = l;
}

static lv_obj_t *app_metric(lv_obj_t *parent, const char *name, const char *value,
                            int32_t x, int32_t y, int32_t w, lv_color_t accent)
{
    lv_obj_t *m = app_card(parent, x, y, w, 76, lv_color_hex(0x102139), accent, 1);
    lv_obj_set_style_radius(m, 14, 0);
    app_label(m, name, 0, 0, w - 28, &lv_font_chinese_16, COLOR_MUTED, false);
    return app_label(m, value, 0, 30, w - 28, &lv_font_chinese_20, accent, false);
}

static void app_evidence_bar(lv_obj_t *parent, const char *name, float value,
                             const char *weight,
                             int32_t x, int32_t y, int32_t w, lv_color_t accent)
{
    char pct[12];
    char weight_text[32];
    if (value < 0.0f) value = 0.0f;
    if (value > 1.0f) value = 1.0f;
    int p = (int)(value * 100.0f + 0.5f);
    snprintf(pct, sizeof(pct), "%d%%", p);
    snprintf(weight_text, sizeof(weight_text), "(%s)", weight ? weight : "信度");

    lv_obj_t *row = app_card(parent, x, y, w, 58, lv_color_hex(0x102139), COLOR_BORDER, 1);
    lv_obj_set_style_radius(row, 14, 0);
    app_label(row, name, 0, 0, w - 154, &lv_font_chinese_16, COLOR_TEXT, false);
    app_label(row, weight_text, w - 154, 0, 86, &lv_font_chinese_16, COLOR_MUTED, false);
    app_label(row, pct, w - 58, 0, 42, &lv_font_chinese_16, accent, false);

    lv_obj_t *track = lv_obj_create(row);
    lv_obj_set_pos(track, 0, 32);
    lv_obj_set_size(track, w - 28, 10);
    lv_obj_set_style_bg_color(track, lv_color_hex(0x1e2d44), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(track, 0, 0);
    lv_obj_set_style_radius(track, 5, 0);
    lv_obj_set_style_pad_all(track, 0, 0);
    lv_obj_remove_flag(track, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *fill = lv_obj_create(track);
    lv_obj_set_pos(fill, 0, 0);
    lv_obj_set_size(fill, (w - 28) * p / 100, 10);
    lv_obj_set_style_bg_color(fill, accent, 0);
    lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(fill, 0, 0);
    lv_obj_set_style_radius(fill, 5, 0);
    lv_obj_set_style_pad_all(fill, 0, 0);
    lv_obj_remove_flag(fill, LV_OBJ_FLAG_SCROLLABLE);
}

static lv_obj_t *app_table_row_w(lv_obj_t *parent, const char *name, const char *value,
                                 const char *unit, const char *state,
                                 int32_t y, int32_t w, lv_color_t accent)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_pos(row, 0, y);
    lv_obj_set_size(row, w, 48);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x102139), 0);
    lv_obj_set_style_bg_opa(row, 210, 0);
    lv_obj_set_style_border_color(row, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    app_label(row, name, 14, 13, 92, &lv_font_chinese_16, COLOR_TEXT, false);
    lv_obj_t *value_label = app_label(row, value, 122, 10, 96, &lv_font_chinese_20, accent, false);
    app_label(row, unit ? unit : "", 216, 15, 60, &lv_font_chinese_16, COLOR_MUTED, false);
    app_label(row, state, w - 110, 13, 92, &lv_font_chinese_16, accent, false);
    return value_label;
}

static lv_obj_t *app_table_row(lv_obj_t *parent, const char *name, const char *value,
                               const char *unit, const char *state,
                               int32_t y, lv_color_t accent)
{
    return app_table_row_w(parent, name, value, unit, state, y, 446, accent);
}

static void app_event_row(lv_obj_t *parent, const char *tag, const char *text,
                          int32_t y, int32_t w, lv_color_t accent)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_pos(row, 0, y);
    lv_obj_set_size(row, w, 52);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x102139), 0);
    lv_obj_set_style_bg_opa(row, 210, 0);
    lv_obj_set_style_border_color(row, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    app_label(row, tag, 14, 15, 76, &lv_font_chinese_16, accent, false);
    app_label(row, text, 96, 14, w - 112, &lv_font_chinese_16, COLOR_TEXT, false);
}

static void app_event_row_compact(lv_obj_t *parent, const char *tag, const char *text,
                                  int32_t y, int32_t w, lv_color_t accent)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_pos(row, 0, y);
    lv_obj_set_size(row, w, 38);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x102139), 0);
    lv_obj_set_style_bg_opa(row, 210, 0);
    lv_obj_set_style_border_color(row, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_radius(row, 10, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    app_label(row, tag, 12, 9, 52, &lv_font_chinese_16, accent, false);
    app_label(row, text, 68, 9, w - 82, &lv_font_chinese_16, COLOR_TEXT, false);
}

static void fmt_float(char *out, size_t out_sz, float v)
{
    snprintf(out, out_sz, "%.1f", (double)v);
}

static const char *ok_warn(bool bad)
{
    return bad ? "异常" : "正常";
}

static lv_color_t ok_warn_color(bool bad)
{
    return bad ? COLOR_DANGER : COLOR_SUCCESS;
}

static void risk_pct(char *out, size_t out_sz, float v)
{
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    snprintf(out, out_sz, "%.0f%%", (double)(v * 100.0f));
}

static float ui_env_load_from_sensor(const sensor_data_t *s)
{
    if (!ui_sensor_has_live_data(s) || s->temperature < -20.0f || s->temperature > 80.0f) {
        return 0.0f;
    }
    float temp_load  = (s->temperature - 24.0f) / 16.0f;
    float smoke_load = ((float)s->smoke_raw - 180.0f) / 520.0f;
    float co2_load   = ((float)s->co2_ppm - 400.0f) / 1000.0f;
    float tvoc_load  = ((float)s->tvoc_ppb) / 300.0f;
    if (temp_load < 0.0f) temp_load = 0.0f; else if (temp_load > 1.0f) temp_load = 1.0f;
    if (smoke_load < 0.0f) smoke_load = 0.0f; else if (smoke_load > 1.0f) smoke_load = 1.0f;
    if (co2_load < 0.0f) co2_load = 0.0f; else if (co2_load > 1.0f) co2_load = 1.0f;
    if (tvoc_load < 0.0f) tvoc_load = 0.0f; else if (tvoc_load > 1.0f) tvoc_load = 1.0f;
    float load = 0.03f + temp_load * 0.055f + smoke_load * 0.077f +
                 co2_load * 0.055f + tvoc_load * 0.033f;
    if (load > 0.24f && !s->temp_alarm && !s->smoke_alarm && !s->gas_alarm) load = 0.24f;
    return load;
}

static const char *risk_level(float v)
{
    if (v >= 0.80f) return "危险";
    if (v >= 0.55f) return "预警";
    if (v >= 0.30f) return "观察";
    return "正常";
}

static void response_labels_apply(void)
{
    char risk[16];
    risk_pct(risk, sizeof(risk), s_ui_risk_fused);
    if (s_resp_top_risk_label) lv_label_set_text(s_resp_top_risk_label, risk);
    if (s_resp_top_door_label) lv_label_set_text(s_resp_top_door_label, s_ui_resp_door_open ? "开启" : "关闭");
    if (s_resp_top_network_label) lv_label_set_text(s_resp_top_network_label, "局域网");
    if (s_resp_door_label) lv_label_set_text(s_resp_door_label, s_ui_resp_door_open ? "开启" : "关闭");
    if (s_resp_fan_label) lv_label_set_text(s_resp_fan_label, s_ui_resp_fan_on ? "开启" : "关闭");
    if (s_resp_buzzer_label) lv_label_set_text(s_resp_buzzer_label, s_ui_resp_buzzer_on ? "报警" : "静音");
    if (s_resp_ack_label) lv_label_set_text(s_resp_ack_label, s_ui_resp_ack ? "已闭环" : "待确认");
    if (s_resp_last_label) lv_label_set_text(s_resp_last_label, s_ui_resp_last);
}

static void on_response_action_click(lv_event_t *e)
{
    ui_response_action_t action = (ui_response_action_t)(intptr_t)lv_event_get_user_data(e);
    if (s_response_action_cb) {
        s_response_action_cb(action);
    }
    response_labels_apply();
}

static void app_response_btn(lv_obj_t *parent, const char *text, int32_t x, int32_t y,
                             int32_t w, lv_color_t color, ui_response_action_t action)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, 54);
    lv_obj_set_style_bg_color(btn, color, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, on_response_action_click, LV_EVENT_CLICKED, (void *)(intptr_t)action);

    lv_obj_t *l = lv_label_create(btn);
    lv_label_set_text(l, text ? text : "");
    lv_obj_set_style_text_font(l, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_center(l);
}

static void app_detail_card(lv_obj_t *parent, const char *title, const char *body,
                            int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *box = app_card(parent, x, y, w, h, COLOR_SURFACE, COLOR_BORDER, 1);
    lv_obj_add_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_AUTO);
    app_label(box, title, 0, 0, w - 30, &lv_font_chinese_20, COLOR_ACCENT, false);
    app_label(box, body, 0, 40, w - 34, &lv_font_chinese_16, COLOR_TEXT, true);
}

static void app_url_from_body(const char *body, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    snprintf(out, out_sz, "http://labguardian.local/");
    if (!body) return;
    const char *url = strstr(body, "http://");
    if (!url) url = strstr(body, "https://");
    if (!url) return;
    size_t n = 0;
    while (url[n] && url[n] > ' ' && n < out_sz - 1) {
        out[n] = url[n];
        n++;
    }
    out[n] = '\0';
}

static void app_qr_card(lv_obj_t *parent, const char *body, int32_t x, int32_t y)
{
    lv_obj_t *qr_card = app_card(parent, x, y, 256, 330, lv_color_hex(0x101f34), COLOR_ACCENT, 2);
    app_label(qr_card, "扫码进入 Web 后台", 0, 0, 228, &lv_font_chinese_20, COLOR_TEXT, false);
    char qr_data[180];
    app_url_from_body(body, qr_data, sizeof(qr_data));
#if LV_USE_QRCODE
    lv_obj_t *qr = lv_qrcode_create(qr_card);
    lv_qrcode_set_size(qr, 190);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_qrcode_set_quiet_zone(qr, true);
    lv_qrcode_set_data(qr, qr_data);
    lv_obj_set_pos(qr, 19, 48);
#else
    lv_obj_t *qr = lv_obj_create(qr_card);
    lv_obj_set_pos(qr, 19, 48);
    lv_obj_set_size(qr, 190, 190);
    lv_obj_set_style_bg_color(qr, lv_color_white(), 0);
    lv_obj_set_style_border_width(qr, 0, 0);
    lv_obj_set_style_radius(qr, 8, 0);
    lv_obj_remove_flag(qr, LV_OBJ_FLAG_SCROLLABLE);
#endif
    /* The QR payload carries the current P4 address. Keep the lower area
     * clear: a separate label is redundant and may be clipped on the LCD. */
}

static void app_render_inspection(lv_obj_t *root, const char *body)
{
    (void)body;
    char temp[16], hum[16], co2[16], tvoc[16], smoke[16];
    const sensor_data_t *d = &s_last_ui_sensor;
    if (s_have_ui_sensor) {
        fmt_float(temp, sizeof(temp), d->temperature);
        fmt_float(hum, sizeof(hum), d->humidity);
        snprintf(co2, sizeof(co2), "%u", d->co2_ppm);
        snprintf(tvoc, sizeof(tvoc), "%u", d->tvoc_ppb);
        snprintf(smoke, sizeof(smoke), "%u", d->smoke_raw);
    } else {
        snprintf(temp, sizeof(temp), "--");
        snprintf(hum, sizeof(hum), "--");
        snprintf(co2, sizeof(co2), "--");
        snprintf(tvoc, sizeof(tvoc), "--");
        snprintf(smoke, sizeof(smoke), "--");
    }

    lv_obj_t *env = app_card(root, 28, 96, 486, 420, COLOR_SURFACE, COLOR_BORDER, 1);
    app_label(env, "实验室环境参数", 0, 0, 260, &lv_font_chinese_20, COLOR_TEXT, false);
    app_label(env, "参数", 14, 44, 80, &lv_font_chinese_16, COLOR_MUTED, false);
    app_label(env, "数值", 126, 44, 80, &lv_font_chinese_16, COLOR_MUTED, false);
    app_label(env, "单位", 220, 44, 80, &lv_font_chinese_16, COLOR_MUTED, false);
    app_label(env, "状态", 336, 44, 80, &lv_font_chinese_16, COLOR_MUTED, false);
    const char *temp_state = s_have_ui_sensor ? ok_warn(d->temp_alarm) : "等待";
    const char *hum_state = s_have_ui_sensor ? "正常" : "等待";
    const char *gas_state = s_have_ui_sensor ? ok_warn(d->gas_alarm) : "等待";
    const char *smoke_state = s_have_ui_sensor ? ok_warn(d->smoke_alarm) : "等待";
    s_ins_temp_label = app_table_row(env, "温度", temp, "C", temp_state, 76,
                                     s_have_ui_sensor ? ok_warn_color(d->temp_alarm) : COLOR_MUTED);
    s_ins_hum_label = app_table_row(env, "湿度", hum, "%", hum_state, 132,
                                    s_have_ui_sensor ? COLOR_ACCENT : COLOR_MUTED);
    s_ins_co2_label = app_table_row(env, "CO2", co2, "ppm", gas_state, 188,
                                    s_have_ui_sensor ? ok_warn_color(d->gas_alarm) : COLOR_MUTED);
    s_ins_tvoc_label = app_table_row(env, "TVOC", tvoc, "ppb", gas_state, 244,
                                     s_have_ui_sensor ? ok_warn_color(d->gas_alarm) : COLOR_MUTED);
    s_ins_smoke_label = app_table_row(env, "烟雾", smoke, "ADC", smoke_state, 300,
                                      s_have_ui_sensor ? ok_warn_color(d->smoke_alarm) : COLOR_MUTED);
    s_ins_door_label = app_table_row(env, "门禁", d->door_open ? "开启" : "关闭", "", "受控", 356, COLOR_PRIMARY);

    lv_obj_t *live = app_card(root, 542, 96, 214, 420, lv_color_hex(0x0e2a3d), COLOR_ACCENT, 2);
    app_label(live, "本次巡检", 0, 0, 186, &lv_font_chinese_20, COLOR_TEXT, false);
    char inspection_state[64];
    if (s_ui_inspection_risk >= 0.0f) {
        snprintf(inspection_state, sizeof(inspection_state), "%s  %.0f%%",
                 s_ui_inspection_status, (double)(s_ui_inspection_risk * 100.0f));
    } else {
        snprintf(inspection_state, sizeof(inspection_state), "%s", s_ui_inspection_status);
    }
    lv_color_t inspection_color = s_ui_inspection_risk >= 0.80f ? COLOR_DANGER :
                                  s_ui_inspection_risk >= 0.25f ? COLOR_WARNING :
                                  s_ui_inspection_risk >= 0.0f  ? COLOR_SUCCESS : COLOR_PRIMARY;
    s_ins_result_state_label = app_label(live, inspection_state, 0, 42, 186,
                                         &lv_font_chinese_20, inspection_color, false);
    app_label(live, "结论", 0, 82, 186, &lv_font_chinese_16, COLOR_MUTED, false);
    s_ins_result_summary_label = app_label(live, s_ui_inspection_summary, 0, 106, 186,
                                           &lv_font_chinese_16, COLOR_TEXT, true);
    lv_obj_set_height(s_ins_result_summary_label, 68);
    app_label(live, "可见证据", 0, 180, 186, &lv_font_chinese_16, COLOR_MUTED, false);
    s_ins_result_evidence_label = app_label(live, s_ui_inspection_evidence, 0, 204, 186,
                                            &lv_font_chinese_16, COLOR_TEXT, true);
    lv_obj_set_height(s_ins_result_evidence_label, 92);
    app_label(live, "建议", 0, 302, 186, &lv_font_chinese_16, COLOR_MUTED, false);
    s_ins_result_action_label = app_label(live, s_ui_inspection_action, 0, 326, 186,
                                          &lv_font_chinese_16, COLOR_ACCENT, true);
    lv_obj_set_height(s_ins_result_action_label, 62);

    lv_obj_t *ops = app_card(root, 784, 96, 212, 420, COLOR_SURFACE, COLOR_BORDER, 1);
    app_label(ops, "巡检操作", 0, 0, 184, &lv_font_chinese_20, COLOR_TEXT, false);
    app_action_btn(ops, "开始巡检", 0, 60, 184, COLOR_ACCENT, BTN_START_PATROL);
    app_action_btn(ops, "风险详情", 0, 124, 184, COLOR_WARNING, BTN_RISK_MIND);
    app_action_btn(ops, "语音巡检", 0, 188, 184, COLOR_PRIMARY, BTN_VOICE_QUERY);
    app_action_btn(ops, "打开后台", 0, 252, 184, lv_color_hex(0x16a085), BTN_WEB_CONSOLE);
    char patrol_result[24];
    snprintf(patrol_result, sizeof(patrol_result), "%d次 / 异常%d", s_ui_patrols, s_ui_vision_abnormal);
    s_ins_patrol_label = app_metric(ops, "巡检结果", patrol_result, 0, 324, 184,
                                    s_ui_vision_abnormal ? COLOR_WARNING : COLOR_SUCCESS);
}

static void app_render_risk(lv_obj_t *root, const char *body)
{
    (void)body;
    char fused[16], tier1[16], anomaly[16], vision[16], conflict[16], load[16], temp[16], co2[16], smoke[16];
    risk_pct(fused, sizeof(fused), s_ui_risk_fused);
    risk_pct(tier1, sizeof(tier1), s_ui_risk_tier1);
    risk_pct(anomaly, sizeof(anomaly), s_ui_risk_anomaly);
    risk_pct(vision, sizeof(vision), s_ui_risk_vision);
    risk_pct(conflict, sizeof(conflict), s_ui_risk_conflict);
    risk_pct(load, sizeof(load), ui_env_load_from_sensor(&s_last_ui_sensor));
    if (ui_sensor_has_live_data(&s_last_ui_sensor)) {
        fmt_float(temp, sizeof(temp), s_last_ui_sensor.temperature);
        snprintf(co2, sizeof(co2), "%u", s_last_ui_sensor.co2_ppm);
        snprintf(smoke, sizeof(smoke), "%u", s_last_ui_sensor.smoke_raw);
    } else {
        snprintf(temp, sizeof(temp), "--");
        snprintf(co2, sizeof(co2), "--");
        snprintf(smoke, sizeof(smoke), "--");
    }

    lv_obj_t *score = app_card(root, 28, 96, 300, 420, lv_color_hex(0x2c1620), COLOR_DANGER, 2);
    app_label(score, "风险大脑", 0, 0, 272, &lv_font_chinese_20, COLOR_TEXT, false);
    app_label(score, "D-S 证据融合评分", 0, 38, 272, &lv_font_chinese_16, COLOR_MUTED, false);
    lv_obj_t *ring = lv_obj_create(score);
    lv_obj_set_pos(ring, 48, 82);
    lv_obj_set_size(ring, 176, 176);
    lv_obj_set_style_radius(ring, 88, 0);
    lv_obj_set_style_bg_color(ring, COLOR_DANGER, 0);
    lv_obj_set_style_bg_opa(ring, 45, 0);
    lv_obj_set_style_border_color(ring, COLOR_DANGER, 0);
    lv_obj_set_style_border_width(ring, 8, 0);
    lv_obj_remove_flag(ring, LV_OBJ_FLAG_SCROLLABLE);
    s_risk_fused_label = lv_label_create(ring);
    lv_label_set_text(s_risk_fused_label, fused);
    lv_obj_set_style_text_font(s_risk_fused_label, &lv_font_chinese_20, 0);
    lv_obj_set_style_text_color(s_risk_fused_label, COLOR_DANGER, 0);
    lv_obj_align(s_risk_fused_label, LV_ALIGN_CENTER, 0, -18);
    s_risk_level_label = lv_label_create(ring);
    lv_label_set_text(s_risk_level_label, risk_level(s_ui_risk_fused));
    lv_obj_set_style_text_font(s_risk_level_label, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(s_risk_level_label, COLOR_TEXT, 0);
    lv_obj_align(s_risk_level_label, LV_ALIGN_CENTER, 0, 22);
    s_risk_load_label = app_metric(score, "环境负荷", load, 0, 286, 132, COLOR_ACCENT);
    app_metric(score, "证据冲突", conflict, 152, 286, 132, s_ui_risk_conflict > 0.45f ? COLOR_WARNING : COLOR_SUCCESS);
    app_action_btn(score, "应急处置", 0, 370, 132, COLOR_DANGER, BTN_RESPONSE_CENTER);
    app_action_btn(score, "远程后台", 152, 370, 132, lv_color_hex(0x16a085), BTN_WEB_CONSOLE);

    lv_obj_t *fusion = app_card(root, 356, 96, 620, 248, COLOR_SURFACE, COLOR_BORDER, 1);
    app_label(fusion, "融合计算详情", 0, 0, 180, &lv_font_chinese_20, COLOR_TEXT, false);
    app_chip(fusion, "边缘计算", 206, 0, COLOR_PRIMARY);
    app_chip(fusion, "证据融合", 326, 0, COLOR_ACCENT);
    app_evidence_bar(fusion, "传感器硬规则", s_ui_risk_tier1, "权重85%", 0, 48, 280, COLOR_DANGER);
    app_evidence_bar(fusion, "自适应基线", s_ui_risk_anomaly, "权重75%", 306, 48, 280, COLOR_WARNING);
    app_evidence_bar(fusion, "K230视觉证据", s_ui_risk_vision, "权重70%", 0, 124, 280, COLOR_ACCENT);
    app_evidence_bar(fusion, "D-S融合输出", s_ui_risk_fused, "融合结果", 306, 124, 280, COLOR_DANGER);
    app_label(fusion, s_ui_risk_conflict > 0.45f ?
              "链路：证据存在冲突，建议进入处置中心人工确认" :
              "链路：融合风险只来自证据输入；环境负荷单独用于趋势观察",
              0, 206, 586, &lv_font_chinese_16, COLOR_MUTED, false);

    lv_obj_t *detail = app_card(root, 356, 368, 620, 158, COLOR_SURFACE, COLOR_BORDER, 1);
    app_label(detail, "现场证据快照", 0, 0, 180, &lv_font_chinese_20, COLOR_TEXT, false);
    s_risk_temp_label = app_metric(detail, "温度", temp, 0, 48, 132, ok_warn_color(s_last_ui_sensor.temp_alarm));
    s_risk_co2_label = app_metric(detail, "CO2", co2, 152, 48, 132, ok_warn_color(s_last_ui_sensor.gas_alarm));
    s_risk_smoke_label = app_metric(detail, "烟雾", smoke, 304, 48, 132, ok_warn_color(s_last_ui_sensor.smoke_alarm));
    s_risk_door_label = app_metric(detail, "门禁", s_last_ui_sensor.door_open ? "开启" : "关闭", 456, 48, 132, COLOR_PRIMARY);
}

static void app_render_briefing(lv_obj_t *root, const char *body)
{
    (void)body;
    char patrols[16], abnormal[16], alarms[16], access[16], env[48], close_state[32];
    snprintf(patrols, sizeof(patrols), "%d", s_ui_patrols);
    snprintf(abnormal, sizeof(abnormal), "%d", s_ui_vision_abnormal);
    snprintf(alarms, sizeof(alarms), "%d", s_ui_sensor_alarms);
    snprintf(access, sizeof(access), "%d/%d", s_ui_access_granted, s_ui_access_denied);
    snprintf(env, sizeof(env), "%.1fC  %uppm  烟雾%u",
             s_last_ui_sensor.temperature, s_last_ui_sensor.co2_ppm, s_last_ui_sensor.smoke_raw);
    const bool has_event = s_ui_sensor_alarms > 0 ||
                           s_ui_vision_abnormal > 0 ||
                           s_ui_access_denied > 0;
    const bool need_check = has_event && !s_ui_resp_ack;
    snprintf(close_state, sizeof(close_state), "%s",
             !has_event ? "无需确认" : (s_ui_resp_ack ? "已闭环" : "待确认"));

    lv_obj_t *cover = app_card(root, 28, 96, 300, 420, lv_color_hex(0x211a34), lv_color_hex(0x8e44ad), 2);
    app_label(cover, "今日安全日报", 0, 0, 272, &lv_font_chinese_20, COLOR_TEXT, false);
    app_label(cover, "P4 边缘监管日报", 0, 34, 272, &lv_font_chinese_16, COLOR_MUTED, false);
    app_metric(cover, "今日结论", need_check ? "需复核" : "安全", 0, 86, 284, need_check ? COLOR_WARNING : COLOR_SUCCESS);
    app_metric(cover, "巡检次数", patrols, 0, 180, 132, COLOR_ACCENT);
    app_metric(cover, "视觉异常", abnormal, 152, 180, 132, COLOR_WARNING);
    app_metric(cover, "告警事件", alarms, 0, 276, 132, COLOR_DANGER);
    app_metric(cover, "事件闭环", close_state, 152, 276, 132,
               need_check ? COLOR_DANGER : COLOR_SUCCESS);
    app_action_btn(cover, "生成日报", 0, 366, 132, lv_color_hex(0x8e44ad), BTN_GENERATE_REPORT);
    app_action_btn(cover, "刷新数据", 152, 366, 132, lv_color_hex(0x16a085), BTN_BRIEFING);

    lv_obj_t *report = app_card(root, 356, 96, 620, 420, COLOR_SURFACE, COLOR_BORDER, 1);
    app_label(report, "日报卡片", 0, 0, 160, &lv_font_chinese_20, COLOR_TEXT, false);
    app_chip(report, need_check ? "待复核" : "已归档", 470, 0, need_check ? COLOR_WARNING : COLOR_SUCCESS);
    app_metric(report, "环境状况", env, 0, 38, 282, COLOR_ACCENT);
    app_metric(report, "门禁通过/拒绝", access, 304, 38, 282, COLOR_PRIMARY);
    app_metric(report, "风险状态", need_check ? "有待确认项" : "无未闭环风险", 0, 118, 282, need_check ? COLOR_WARNING : COLOR_SUCCESS);
    app_metric(report, "同步状态", "P4本地 + SD留痕", 304, 118, 282, lv_color_hex(0x16a085));
    app_label(report, "关键事件", 0, 198, 160, &lv_font_chinese_20, COLOR_TEXT, false);
    app_event_row_compact(report, "01", s_ui_event1, 228, 586, COLOR_SUCCESS);
    app_event_row_compact(report, "02", s_ui_event2, 260, 586, COLOR_ACCENT);
    app_event_row_compact(report, "03", s_ui_event3, 292, 586, COLOR_WARNING);
    app_event_row_compact(report, "04", s_ui_event4, 324, 586, COLOR_PRIMARY);
    app_event_row_compact(report, "05", s_ui_event5, 356, 586, COLOR_MUTED);
}

static void app_render_web(lv_obj_t *root, const char *body)
{
    app_qr_card(root, body, 28, 110);
    lv_obj_t *center = app_card(root, 320, 110, 300, 424, lv_color_hex(0x102f2b), lv_color_hex(0x16a085), 2);
    app_label(center, "远程控制", 0, 0, 272, &lv_font_chinese_20, COLOR_TEXT, false);
    app_action_btn(center, "刷新后台", 0, 96, 132, lv_color_hex(0x16a085), BTN_WEB_CONSOLE);
    app_action_btn(center, "开始巡检", 152, 96, 132, COLOR_ACCENT, BTN_START_PATROL);
    app_action_btn(center, "生成日报", 0, 152, 132, lv_color_hex(0x8e44ad), BTN_GENERATE_REPORT);
    app_action_btn(center, "风险大脑", 152, 152, 132, COLOR_WARNING, BTN_RISK_MIND);
    app_metric(center, "局域网入口", "二维码", 0, 232, 132, COLOR_ACCENT);
    app_metric(center, "同步状态", "待接入", 152, 232, 132, COLOR_SUCCESS);
    app_metric(center, "离线缓存", "可补发", 0, 328, 132, COLOR_WARNING);
    app_metric(center, "远程命令", "本地演示", 152, 328, 132, COLOR_PRIMARY);
    lv_obj_t *net = app_card(root, 652, 110, 344, 424, COLOR_SURFACE, COLOR_BORDER, 1);
    app_label(net, "连接状态", 0, 0, 180, &lv_font_chinese_20, COLOR_TEXT, false);
    app_metric(net, "访问方式", "局域网", 0, 56, 146, COLOR_ACCENT);
    app_metric(net, "二维码", "可扫码", 166, 56, 146, COLOR_SUCCESS);
    app_metric(net, "P4 上报", "待接入", 0, 152, 146, COLOR_WARNING);
    app_metric(net, "命令下发", "演示", 166, 152, 146, COLOR_PRIMARY);
    app_table_row_w(net, "后台", "在线", "", "正常", 248, 312, COLOR_SUCCESS);
}

static void app_render_response(lv_obj_t *root, const char *body)
{
    (void)body;
    s_ui_resp_door_open = s_last_ui_sensor.door_open;
    lv_obj_t *ops = app_card(root, 28, 96, 300, 420, lv_color_hex(0x32181b), COLOR_DANGER, 2);
    app_label(ops, "手动应急控制", 0, 0, 272, &lv_font_chinese_20, COLOR_TEXT, false);
    app_response_btn(ops, "临时开门", 0, 64, 132, COLOR_PRIMARY, UI_RESPONSE_DOOR_OPEN);
    app_response_btn(ops, "立即锁门", 152, 64, 132, COLOR_DANGER, UI_RESPONSE_DOOR_CLOSE);
    app_response_btn(ops, "打开风扇", 0, 138, 132, COLOR_ACCENT, UI_RESPONSE_FAN_ON);
    app_response_btn(ops, "关闭风扇", 152, 138, 132, COLOR_MUTED, UI_RESPONSE_FAN_OFF);
    app_response_btn(ops, "蜂鸣报警", 0, 212, 132, COLOR_WARNING, UI_RESPONSE_BUZZER_ON);
    app_response_btn(ops, "关闭蜂鸣", 152, 212, 132, COLOR_SUCCESS, UI_RESPONSE_BUZZER_OFF);
    app_response_btn(ops, "确认闭环", 0, 286, 284, COLOR_SUCCESS, UI_RESPONSE_ACK);
    app_action_btn(ops, "查看风险", 0, 360, 132, COLOR_WARNING, BTN_RISK_MIND);
    app_action_btn(ops, "查看后台", 152, 360, 132, lv_color_hex(0x16a085), BTN_WEB_CONSOLE);

    char risk[16];
    risk_pct(risk, sizeof(risk), s_ui_risk_fused);
    s_resp_top_risk_label = app_metric(root, "当前风险", risk, 356, 96, 190, COLOR_WARNING);
    s_resp_top_door_label = app_metric(root, "门禁状态", s_ui_resp_door_open ? "开启" : "关闭", 570, 96, 190, COLOR_PRIMARY);
    s_resp_top_network_label = app_metric(root, "网络状态", "局域网", 784, 96, 190, COLOR_SUCCESS);
    lv_obj_t *state = app_card(root, 356, 196, 620, 320, COLOR_SURFACE, COLOR_BORDER, 1);
    app_label(state, "执行器状态", 0, 0, 180, &lv_font_chinese_20, COLOR_TEXT, false);
    s_resp_door_label = app_table_row(state, "门禁", s_ui_resp_door_open ? "开启" : "关闭", "", "可控", 52, COLOR_PRIMARY);
    s_resp_fan_label = app_table_row(state, "风扇", s_ui_resp_fan_on ? "开启" : "关闭", "", s_last_ui_sensor.gas_alarm ? "建议开启" : "受控", 108, s_ui_resp_fan_on ? COLOR_ACCENT : COLOR_MUTED);
    s_resp_buzzer_label = app_table_row(state, "蜂鸣", s_ui_resp_buzzer_on ? "报警" : "静音", "", risk_level(s_ui_risk_fused), 164, s_ui_resp_buzzer_on ? COLOR_WARNING : COLOR_SUCCESS);
    s_resp_ack_label = app_table_row(state, "事件闭环", s_ui_resp_ack ? "已闭环" : "待确认", "", "人工", 220, s_ui_resp_ack ? COLOR_SUCCESS : COLOR_DANGER);
    s_resp_last_label = app_label(state, s_ui_resp_last, 0, 278, 586, &lv_font_chinese_16, COLOR_MUTED, false);

    lv_obj_t *advice = app_card(root, 356, 528, 620, 44, lv_color_hex(0x102139), COLOR_BORDER, 1);
    const char *advice_text = s_ui_risk_fused >= 0.80f ? "推荐动作：锁门 + 通风 + 蜂鸣报警，并要求人工确认闭环" :
                              s_ui_risk_fused >= 0.55f ? "推荐动作：打开通风，推送后台，等待人工复核" :
                              "推荐动作：保持采样，必要时可手动演练处置链路";
    app_label(advice, advice_text, 0, 6, 586, &lv_font_chinese_16,
              s_ui_risk_fused >= 0.80f ? COLOR_DANGER : s_ui_risk_fused >= 0.55f ? COLOR_WARNING : COLOR_ACCENT,
              false);
}

static void app_render_voice(lv_obj_t *root, const char *body)
{
    lv_obj_t *hero = app_card(root, 28, 96, 300, 420, lv_color_hex(0x13203f), COLOR_PRIMARY, 2);
    app_label(hero, "语音实验助理", 0, 0, 272, &lv_font_chinese_20, COLOR_TEXT, false);
    app_voice_hold_btn(hero, 0, 56, 272, 88);
    s_voice_page_asr = app_metric(hero, "收音状态", s_ui_voice_asr, 0, 172, 132, COLOR_PRIMARY);
    s_voice_page_intent = app_metric(hero, "理解状态", s_ui_voice_intent, 152, 172, 132, COLOR_ACCENT);
    s_voice_page_tool = app_metric(hero, "任务状态", s_ui_voice_tool, 0, 268, 284, COLOR_WARNING);
    app_action_btn(hero, "开始巡检", 0, 364, 132, COLOR_ACCENT, BTN_START_PATROL);
    app_action_btn(hero, "生成简报", 152, 364, 132, lv_color_hex(0x8e44ad), BTN_GENERATE_REPORT);

    lv_obj_t *answer = app_card(root, 360, 96, 618, 420, COLOR_SURFACE, COLOR_BORDER, 1);
    app_label(answer, "当前对话", 0, 0, 240, &lv_font_chinese_20, COLOR_TEXT, false);
    app_label(answer,
              body && body[0] ? body : "电子、物理、化学按需检索，关键提示上屏，完整说明语音播报。",
              0, 38, 560, &lv_font_chinese_16, COLOR_MUTED, true);
    lv_obj_t *reply = app_card(answer, 0, 86, 586, 292, lv_color_hex(0x102139), COLOR_BORDER, 1);
    lv_obj_add_flag(reply, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(reply, LV_SCROLLBAR_MODE_AUTO);
    app_label(reply, "你说", 0, 0, 120, &lv_font_chinese_16, COLOR_ACCENT, false);
    s_voice_page_user = app_label(reply, s_ui_voice_user, 0, 30, 548, &lv_font_chinese_16, COLOR_TEXT, true);
    /* A 20-second command can span several lines.  Keep five visible lines
     * and let the enclosing card scroll instead of clipping ASR text. */
    lv_obj_set_height(s_voice_page_user, 96);
    app_label(reply, "关键提示", 0, 138, 120, &lv_font_chinese_16, COLOR_WARNING, false);
    s_voice_page_reply = app_label(reply, s_ui_voice_reply, 0, 170, 548, &lv_font_chinese_16, COLOR_TEXT, true);
    lv_obj_set_height(s_voice_page_reply, LV_SIZE_CONTENT);
}

static void app_render_generic(lv_obj_t *root, const char *body)
{
    app_detail_card(root, "功能详情", body, 56, 104, 912, 410);
}

void ui_manager_show_app_panel(const char *title,
                               const char *subtitle,
                               const char *body)
{
    if (!s_display || !title || !body) return;
    /* Programmatic page replacement is a cancellation, never an implicit
     * submission.  This also covers the top-right Return button path. */
    if (s_voice_active) {
        s_voice_active = false;
        s_voice_suppress_click = false;
        if (s_voice_cancel_cb) s_voice_cancel_cb();
    }
    if (!lvgl_port_lock(200)) return;

    if (s_app_panel) {
        lv_obj_del(s_app_panel);
        s_app_panel = NULL;
    }
    ui_manager_clear_app_live_handles();

    s_app_panel = lv_obj_create(lv_display_get_screen_active(s_display));
    lv_obj_set_pos(s_app_panel, 0, 0);
    lv_obj_set_size(s_app_panel, 1024, 600);
    lv_obj_set_style_bg_color(s_app_panel, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_app_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_app_panel, 0, 0);
    lv_obj_set_style_radius(s_app_panel, 0, 0);
    lv_obj_remove_flag(s_app_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *top = lv_obj_create(s_app_panel);
    lv_obj_set_pos(top, 0, 0);
    lv_obj_set_size(top, 1024, 76);
    lv_obj_set_style_bg_color(top, COLOR_TITLE_BG, 0);
    lv_obj_set_style_bg_opa(top, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(top, 0, 0);
    lv_obj_set_style_pad_all(top, 0, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    app_label(top, title, 28, 12, 260, &lv_font_chinese_20, COLOR_TEXT, false);
    app_label(top, subtitle ? subtitle : "", 28, 44, 560, &lv_font_chinese_16, COLOR_MUTED, false);
    app_chip(top, "P4 主控", 646, 22, COLOR_PRIMARY);
    app_chip(top, "AI 复核", 772, 22, COLOR_ACCENT);

    lv_obj_t *close = lv_btn_create(top);
    lv_obj_set_size(close, 82, 42);
    lv_obj_set_pos(close, 914, 17);
    lv_obj_set_style_bg_color(close, COLOR_DANGER, 0);
    lv_obj_set_style_radius(close, 21, 0);
    lv_obj_add_event_cb(close, app_panel_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t *close_l = lv_label_create(close);
    lv_label_set_text(close_l, "返回");
    lv_obj_set_style_text_color(close_l, lv_color_white(), 0);
    lv_obj_set_style_text_font(close_l, &lv_font_chinese_16, 0);
    lv_obj_center(close_l);

    if (strstr(title, "智能巡检")) {
        app_render_inspection(s_app_panel, body);
    } else if (strstr(title, "风险大脑")) {
        app_render_risk(s_app_panel, body);
    } else if (strstr(title, "安全简报")) {
        app_render_briefing(s_app_panel, body);
    } else if (strstr(title, "远程后台")) {
        app_render_web(s_app_panel, body);
    } else if (strstr(title, "处置中心")) {
        app_render_response(s_app_panel, body);
    } else if (strstr(title, "语音助手")) {
        app_render_voice(s_app_panel, body);
    } else {
        app_render_generic(s_app_panel, body);
    }

    lvgl_port_unlock();
}

void ui_manager_update_risk_state(float fused, float tier1, float anomaly,
                                  float vision, float conflict, const char *scene)
{
    s_ui_risk_fused = fused;
    s_ui_risk_tier1 = tier1;
    s_ui_risk_anomaly = anomaly;
    s_ui_risk_vision = vision;
    s_ui_risk_conflict = conflict;
    snprintf(s_ui_risk_scene, sizeof(s_ui_risk_scene), "%s", scene ? scene : "NORMAL");

    if (!s_display) return;
    if (!lvgl_port_lock(0)) return;
    if (s_home_risk) {
        char risk_text[40];
        if (!ui_sensor_has_live_data(&s_last_ui_sensor) && s_ui_risk_fused <= 0.001f) {
            snprintf(risk_text, sizeof(risk_text), "风险待采样");
            lv_label_set_text(s_home_risk, risk_text);
            lv_obj_set_style_text_color(s_home_risk, COLOR_MUTED, 0);
        } else {
            snprintf(risk_text, sizeof(risk_text), "风险 %.0f%%，%s",
                     (double)(s_ui_risk_fused * 100.0f),
                     risk_level(s_ui_risk_fused));
            lv_label_set_text(s_home_risk, risk_text);
            lv_obj_set_style_text_color(s_home_risk,
                                        s_ui_risk_fused >= 0.55f ? COLOR_DANGER :
                                        s_ui_risk_fused >= 0.30f ? COLOR_WARNING : COLOR_SUCCESS,
                                        0);
        }
    }
    if (s_resp_top_risk_label) {
        char risk_short[16];
        risk_pct(risk_short, sizeof(risk_short), s_ui_risk_fused);
        lv_label_set_text(s_resp_top_risk_label, risk_short);
    }
    if (s_risk_fused_label) {
        char risk_short[16];
        risk_pct(risk_short, sizeof(risk_short), s_ui_risk_fused);
        lv_label_set_text(s_risk_fused_label, risk_short);
        lv_obj_set_style_text_color(s_risk_fused_label,
                                    s_ui_risk_fused >= 0.55f ? COLOR_DANGER :
                                    s_ui_risk_fused >= 0.30f ? COLOR_WARNING : COLOR_SUCCESS,
                                    0);
    }
    if (s_risk_level_label) {
        lv_label_set_text(s_risk_level_label, risk_level(s_ui_risk_fused));
    }
    if (s_risk_load_label) {
        char load_short[16];
        risk_pct(load_short, sizeof(load_short), ui_env_load_from_sensor(&s_last_ui_sensor));
        lv_label_set_text(s_risk_load_label, load_short);
    }
    if (s_home_decision) {
        if (s_ui_risk_fused >= 0.80f) {
            lv_label_set_text(s_home_decision, "当前结论：高风险，建议立即进入处置中心并同步后台留痕。");
            lv_obj_set_style_text_color(s_home_decision, COLOR_DANGER, 0);
        } else if (s_ui_risk_fused >= 0.55f) {
            lv_label_set_text(s_home_decision, "当前结论：风险升高，建议查看融合证据并人工复核。");
            lv_obj_set_style_text_color(s_home_decision, COLOR_WARNING, 0);
        }
    }
    lvgl_port_unlock();
}

void ui_manager_update_briefing_state(int patrols, int vision_abnormal,
                                      int sensor_alarms, int access_granted,
                                      int access_denied,
                                      const char *event1,
                                      const char *event2,
                                      const char *event3,
                                      const char *event4,
                                      const char *event5)
{
    s_ui_patrols = patrols;
    s_ui_vision_abnormal = vision_abnormal;
    s_ui_sensor_alarms = sensor_alarms;
    s_ui_access_granted = access_granted;
    s_ui_access_denied = access_denied;
    snprintf(s_ui_event1, sizeof(s_ui_event1), "%s", event1 && event1[0] ? event1 : "暂无事件");
    snprintf(s_ui_event2, sizeof(s_ui_event2), "%s", event2 && event2[0] ? event2 : "等待巡检");
    snprintf(s_ui_event3, sizeof(s_ui_event3), "%s", event3 && event3[0] ? event3 : "日报未发送");
    snprintf(s_ui_event4, sizeof(s_ui_event4), "%s", event4 && event4[0] ? event4 : "无更多事件");
    snprintf(s_ui_event5, sizeof(s_ui_event5), "%s", event5 && event5[0] ? event5 : "无更多事件");

    if (!s_display) return;
    if (!lvgl_port_lock(0)) return;
    if (s_home_patrol) {
        lv_label_set_text(s_home_patrol,
                          (s_ui_vision_abnormal || s_ui_sensor_alarms)
                              ? "现场状态：需复核" : "现场状态：受控");
        lv_obj_set_style_text_color(s_home_patrol,
                                    (s_ui_vision_abnormal || s_ui_sensor_alarms) ? COLOR_WARNING : COLOR_PRIMARY,
                                    0);
    }
    lvgl_port_unlock();
}

void ui_manager_update_inspection_result(int patrols, int vision_abnormal,
                                         float risk, const char *status,
                                         const char *summary,
                                         const char *evidence,
                                         const char *action)
{
    s_ui_patrols = patrols;
    s_ui_vision_abnormal = vision_abnormal;
    s_ui_inspection_risk = risk;
    s_ui_inspection_updated_ms = esp_timer_get_time() / 1000;
    if (status) ui_utf8_copy(s_ui_inspection_status, sizeof(s_ui_inspection_status), status);
    if (summary) ui_utf8_copy(s_ui_inspection_summary, sizeof(s_ui_inspection_summary), summary);
    if (evidence) ui_utf8_copy(s_ui_inspection_evidence, sizeof(s_ui_inspection_evidence), evidence);
    if (action) ui_utf8_copy(s_ui_inspection_action, sizeof(s_ui_inspection_action), action);

    if (!s_display) return;
    if (!lvgl_port_lock(200)) return;

    lv_color_t color = risk >= 0.80f ? COLOR_DANGER :
                       risk >= 0.25f ? COLOR_WARNING :
                       risk >= 0.0f  ? COLOR_SUCCESS : COLOR_PRIMARY;
    if (s_ins_result_state_label) {
        char state[64];
        if (risk >= 0.0f) {
            snprintf(state, sizeof(state), "%s  %.0f%%", s_ui_inspection_status,
                     (double)(risk * 100.0f));
        } else {
            snprintf(state, sizeof(state), "%s", s_ui_inspection_status);
        }
        lv_label_set_text(s_ins_result_state_label, state);
        lv_obj_set_style_text_color(s_ins_result_state_label, color, 0);
    }
    if (s_ins_result_summary_label) lv_label_set_text(s_ins_result_summary_label, s_ui_inspection_summary);
    if (s_ins_result_evidence_label) lv_label_set_text(s_ins_result_evidence_label, s_ui_inspection_evidence);
    if (s_ins_result_action_label) lv_label_set_text(s_ins_result_action_label, s_ui_inspection_action);
    if (s_ins_patrol_label) {
        char count[40];
        snprintf(count, sizeof(count), "%d次 / 异常%d", s_ui_patrols, s_ui_vision_abnormal);
        lv_label_set_text(s_ins_patrol_label, count);
        lv_obj_set_style_text_color(s_ins_patrol_label,
                                    (risk >= 0.25f || s_ui_vision_abnormal) ? COLOR_WARNING : COLOR_SUCCESS,
                                    0);
    }
    if (s_home_patrol) {
        lv_label_set_text(s_home_patrol,
                          (risk >= 0.25f || s_ui_vision_abnormal || s_ui_sensor_alarms)
                              ? "现场状态：需复核" : "现场状态：受控");
        lv_obj_set_style_text_color(s_home_patrol,
                                    (risk >= 0.25f || s_ui_vision_abnormal || s_ui_sensor_alarms)
                                        ? COLOR_WARNING : COLOR_PRIMARY,
                                    0);
    }
    lvgl_port_unlock();
}

bool ui_manager_get_inspection_result(int *patrols, float *risk,
                                      int64_t *age_ms,
                                      char *status, size_t status_size,
                                      char *summary, size_t summary_size,
                                      char *evidence, size_t evidence_size,
                                      char *action, size_t action_size)
{
    if (patrols) *patrols = s_ui_patrols;
    if (risk) *risk = s_ui_inspection_risk;
    if (age_ms) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        *age_ms = s_ui_inspection_updated_ms > 0
                    ? now_ms - s_ui_inspection_updated_ms : -1;
    }
    if (status && status_size) ui_utf8_copy(status, status_size, s_ui_inspection_status);
    if (summary && summary_size) ui_utf8_copy(summary, summary_size, s_ui_inspection_summary);
    if (evidence && evidence_size) ui_utf8_copy(evidence, evidence_size, s_ui_inspection_evidence);
    if (action && action_size) ui_utf8_copy(action, action_size, s_ui_inspection_action);
    return s_ui_patrols > 0 && s_ui_inspection_risk >= 0.0f;
}

void ui_manager_set_response_action_callback(ui_response_action_cb_t cb)
{
    s_response_action_cb = cb;
}

void ui_manager_update_response_state(bool door_open, bool fan_on,
                                      bool buzzer_on, bool acknowledged,
                                      const char *last_action)
{
    s_ui_resp_door_open = door_open;
    s_ui_resp_fan_on = fan_on;
    s_ui_resp_buzzer_on = buzzer_on;
    s_ui_resp_ack = acknowledged;
    if (last_action) {
        snprintf(s_ui_resp_last, sizeof(s_ui_resp_last), "%s", last_action);
    }

    if (!s_display) return;
    if (!lvgl_port_lock(0)) return;
    response_labels_apply();
    lvgl_port_unlock();
}

void ui_manager_update_voice_panel(const char *asr_state,
                                   const char *intent_state,
                                   const char *tool_state,
                                   const char *reply_text)
{
    /* Cache first: ASR/LLM callbacks are one-shot.  Even if LVGL is briefly
     * busy, reopening the page must show the terminal result instead of a
     * stale "识别中" state. */
    if (asr_state) ui_utf8_copy(s_ui_voice_asr, sizeof(s_ui_voice_asr), asr_state);
    if (asr_state && strcmp(asr_state, "已识别") == 0 && intent_state && intent_state[0]) {
        ui_utf8_copy(s_ui_voice_user, sizeof(s_ui_voice_user), intent_state);
        ui_utf8_copy(s_ui_voice_intent, sizeof(s_ui_voice_intent), "已理解");
    } else if (intent_state) {
        ui_utf8_copy(s_ui_voice_intent, sizeof(s_ui_voice_intent), intent_state);
    }
    if (tool_state) ui_utf8_copy(s_ui_voice_tool, sizeof(s_ui_voice_tool), tool_state);
    if (reply_text) ui_utf8_copy(s_ui_voice_reply, sizeof(s_ui_voice_reply), reply_text);

    bool locked = false;
    if (s_display) {
        locked = lvgl_port_lock(200);
        if (!locked) {
            ESP_LOGW(TAG, "Voice labels deferred: LVGL busy; cache retained");
            return;
        }
    }

    if (s_display) {
        if (s_voice_page_asr) lv_label_set_text(s_voice_page_asr, s_ui_voice_asr);
        if (s_voice_page_intent) lv_label_set_text(s_voice_page_intent, s_ui_voice_intent);
        if (s_voice_page_tool) lv_label_set_text(s_voice_page_tool, s_ui_voice_tool);
        if (s_voice_page_user) lv_label_set_text(s_voice_page_user, s_ui_voice_user);
        if (s_voice_page_reply) lv_label_set_text(s_voice_page_reply, s_ui_voice_reply);
        lvgl_port_unlock();
    }
}

/* ── Vision / VLM alert ── */
void ui_manager_show_vision_alert(const char *description)
{
    ui_manager_show_alert(UI_ALERT_WARNING, description);
}

/* ── Full-screen report ── */
void ui_manager_show_report(const char *report)
{
    ui_manager_show_llm_suggestion(report);
}

/* ── 共享 I2C 总线句柄（相机 SCCB + GT911 共用 I2C_NUM_0） ── */
i2c_master_bus_handle_t ui_manager_get_i2c_bus(void)
{
    return s_shared_i2c_bus;
}

/* ── 获取摄像头预览 buffer ── */
const uint8_t *ui_manager_get_camera_buffer(uint32_t *w, uint32_t *h)
{
    if (w) *w = s_camera_img_w;
    if (h) *h = s_camera_img_h;
    return s_camera_img_buf;
}

/* ── 统一按钮回调注册 ── */
void ui_manager_set_button_callback(ui_btn_cb_t cb)
{
    s_btn_cb = cb;
}

/* ══════════════════════════════════════════════════════════════════
 * FACE ID 弹窗 — 人脸管理界面
 * 标题"FACE ID SYSTEM" + 人数 + 用户列表(删除) + 注册(键盘输入) + 验证 + 关闭
 * ══════════════════════════════════════════════════════════════════ */
static lv_obj_t *s_face_popup = NULL;
static lv_obj_t *s_access_overlay = NULL;
static lv_obj_t *s_access_label = NULL;
static ui_face_popup_cb_t s_face_popup_cb = NULL;
static lv_obj_t *s_face_count_label = NULL;
static lv_obj_t *s_face_list_cont = NULL;
static lv_obj_t *s_face_toast = NULL;
static lv_obj_t *s_face_keyboard = NULL;
static lv_obj_t *s_face_ta = NULL;
static lv_obj_t *s_face_register_modal = NULL;

/* 注册姓名专用紧凑键盘。
 * 注意：这里故意不用 lv_keyboard。
 * lv_keyboard 构造时默认按“屏幕底部键盘”处理，后续尺寸/刷新时容易再次贴底。
 * 注册弹窗需要固定位置，所以改用 lv_buttonmatrix + 手动写入 textarea。
 */
static const char * const s_face_reg_kb_map[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "退格", "\n",
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    "z", "x", "c", "v", "b", "n", "m", "-", "_", "空格", ""
};

static const lv_buttonmatrix_ctrl_t s_face_reg_kb_ctrl[] = {
    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_2 | LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | LV_BUTTONMATRIX_CTRL_CHECKED,

    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,

    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_1,

    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
    LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_3
};

static void on_face_popup_close(lv_event_t *e)
{
    if (s_face_popup_cb) s_face_popup_cb(FACE_POPUP_CLOSE, "");
    ui_manager_hide_face_popup();
}

static void face_toast_show(const char *msg);
static void on_keyboard_ok(lv_event_t *e);
static void on_register_cancel(lv_event_t *e);
static void on_face_reg_key_click(lv_event_t *e);
static void face_list_apply_locked(const char *users, int count);

static void on_face_verify_click(lv_event_t *e)
{
    (void)e;
    if (s_face_popup_cb) s_face_popup_cb(FACE_POPUP_VERIFY, "");
    face_toast_show("正在验证当前人脸...");
}

static void on_face_delete_user(lv_event_t *e)
{
    const char *name = (const char *)lv_event_get_user_data(e);
    if (s_face_popup_cb && name) s_face_popup_cb(FACE_POPUP_DELETE, name);
}

static void on_face_delete_user_cleanup(lv_event_t *e)
{
    void *name = lv_event_get_user_data(e);
    if (name) free(name);
}

/* 键盘确认回调 */
static void on_keyboard_ok(lv_event_t *e)
{
    (void)e;
    const char *txt = s_face_ta ? lv_textarea_get_text(s_face_ta) : "";
    if (txt && txt[0]) {
        if (s_face_popup_cb) s_face_popup_cb(FACE_POPUP_REGISTER, txt);
        face_toast_show("正在注册当前人脸...");
    } else {
        if (s_face_popup_cb) s_face_popup_cb(FACE_POPUP_REGISTER, "");
        face_toast_show("未输入姓名，使用默认编号注册...");
    }
    if (s_face_keyboard) { lv_obj_del(s_face_keyboard); s_face_keyboard = NULL; }
    if (s_face_ta) { s_face_ta = NULL; }
    if (s_face_register_modal) { lv_obj_del(s_face_register_modal); s_face_register_modal = NULL; }
}

static void on_register_cancel(lv_event_t *e)
{
    (void)e;
    if (s_face_keyboard) { lv_obj_del(s_face_keyboard); s_face_keyboard = NULL; }
    if (s_face_ta) { s_face_ta = NULL; }
    if (s_face_register_modal) { lv_obj_del(s_face_register_modal); s_face_register_modal = NULL; }
}

static void on_face_reg_key_click(lv_event_t *e)
{
    if (!s_face_ta) return;

    lv_obj_t *btnm = lv_event_get_target(e);
    uint32_t btn_id = lv_buttonmatrix_get_selected_button(btnm);
    if (btn_id == LV_BUTTONMATRIX_BUTTON_NONE) return;

    const char *txt = lv_buttonmatrix_get_button_text(btnm, btn_id);
    if (!txt) return;

    if (strcmp(txt, "退格") == 0) {
        lv_textarea_delete_char(s_face_ta);
    } else if (strcmp(txt, "空格") == 0) {
        lv_textarea_add_char(s_face_ta, ' ');
    } else {
        lv_textarea_add_text(s_face_ta, txt);
    }
}

/* 注册按钮 → 弹出注册框和键盘 */
static void on_face_register_click(lv_event_t *e)
{
    (void)e;
    if (!ui_manager_is_face_popup_visible()) return;

    if (s_face_keyboard) { lv_obj_del(s_face_keyboard); s_face_keyboard = NULL; }
    if (s_face_register_modal) { lv_obj_del(s_face_register_modal); s_face_register_modal = NULL; }
    s_face_ta = NULL;

    s_face_register_modal = lv_obj_create(s_face_popup);
    lv_obj_set_pos(s_face_register_modal, 382, 18);
    lv_obj_set_size(s_face_register_modal, 630, 566);
    lv_obj_set_style_bg_color(s_face_register_modal, COLOR_TITLE_BG, 0);
    lv_obj_set_style_bg_opa(s_face_register_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_face_register_modal, COLOR_PRIMARY, 0);
    lv_obj_set_style_border_width(s_face_register_modal, 2, 0);
    lv_obj_set_style_radius(s_face_register_modal, 12, 0);
    lv_obj_set_style_pad_all(s_face_register_modal, 14, 0);
    lv_obj_remove_flag(s_face_register_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(s_face_register_modal);
    lv_label_set_text(title, "注册人脸");
    lv_obj_set_style_text_color(title, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(title, &lv_font_chinese_20, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *tip = lv_label_create(s_face_register_modal);
    lv_label_set_text(tip, "输入姓名后确认；留空自动编号。");
    lv_obj_set_size(tip, 590, 26);
    lv_label_set_long_mode(tip, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(tip, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(tip, &lv_font_chinese_16, 0);
    lv_obj_align(tip, LV_ALIGN_TOP_LEFT, 0, 34);

    s_face_ta = lv_textarea_create(s_face_register_modal);
    lv_obj_set_pos(s_face_ta, 0, 62);
    lv_obj_set_size(s_face_ta, 600, 52);
    lv_textarea_set_one_line(s_face_ta, true);
    lv_textarea_set_placeholder_text(s_face_ta, "输入姓名");
    lv_obj_set_style_text_font(s_face_ta, &lv_font_chinese_16, 0);
    lv_obj_set_style_border_color(s_face_ta, COLOR_PRIMARY, 0);
    lv_obj_set_style_radius(s_face_ta, 8, 0);

    s_face_keyboard = lv_buttonmatrix_create(s_face_register_modal);
    lv_buttonmatrix_set_map(s_face_keyboard, s_face_reg_kb_map);
    lv_buttonmatrix_set_ctrl_map(s_face_keyboard, s_face_reg_kb_ctrl);
    lv_obj_set_pos(s_face_keyboard, 0, 122);
    lv_obj_set_size(s_face_keyboard, 600, 292);
    lv_obj_set_style_text_font(s_face_keyboard, &lv_font_chinese_16, 0);
    lv_obj_set_style_pad_top(s_face_keyboard, 0, 0);
    lv_obj_set_style_pad_bottom(s_face_keyboard, 0, 0);
    lv_obj_set_style_pad_left(s_face_keyboard, 0, 0);
    lv_obj_set_style_pad_right(s_face_keyboard, 0, 0);
    lv_obj_set_style_pad_row(s_face_keyboard, 3, 0);
    lv_obj_set_style_pad_column(s_face_keyboard, 4, 0);
    lv_obj_add_event_cb(s_face_keyboard, on_face_reg_key_click, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *ok = lv_btn_create(s_face_register_modal);
    lv_obj_set_pos(ok, 0, 430);
    lv_obj_set_size(ok, 286, 52);
    lv_obj_set_style_bg_color(ok, COLOR_SUCCESS, 0);
    lv_obj_set_style_radius(ok, 8, 0);
    lv_obj_add_event_cb(ok, on_keyboard_ok, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ok_l = lv_label_create(ok);
    lv_label_set_text(ok_l, "确认注册");
    lv_obj_set_style_text_color(ok_l, lv_color_white(), 0);
    lv_obj_set_style_text_font(ok_l, &lv_font_chinese_16, 0);
    lv_obj_center(ok_l);

    lv_obj_t *cancel = lv_btn_create(s_face_register_modal);
    lv_obj_set_pos(cancel, 314, 430);
    lv_obj_set_size(cancel, 286, 52);
    lv_obj_set_style_bg_color(cancel, COLOR_MUTED, 0);
    lv_obj_set_style_radius(cancel, 8, 0);
    lv_obj_add_event_cb(cancel, on_register_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cancel_l = lv_label_create(cancel);
    lv_label_set_text(cancel_l, "取消");
    lv_obj_set_style_text_color(cancel_l, lv_color_white(), 0);
    lv_obj_set_style_text_font(cancel_l, &lv_font_chinese_16, 0);
    lv_obj_center(cancel_l);

    lv_obj_move_foreground(s_face_register_modal);
}

static void face_toast_show_raw(const char *msg)
{
    if (!s_face_toast || !msg) return;
    lv_label_set_text(s_face_toast, msg);
    lv_obj_remove_flag(s_face_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(s_face_toast);
}

static void face_toast_show(const char *msg)
{
    if (!s_face_toast || !msg) return;
    /* A direct local UI action supersedes only statuses queued before it. */
    portENTER_CRITICAL(&s_face_toast_mux);
    s_face_toast_pending_dirty = false;
    portEXIT_CRITICAL(&s_face_toast_mux);
    face_toast_show_raw(msg);
}

static void face_toast_flush_locked(void)
{
    char msg[sizeof(s_face_toast_pending)];
    bool dirty;
    portENTER_CRITICAL(&s_face_toast_mux);
    dirty = s_face_toast_pending_dirty;
    if (dirty) {
        memcpy(msg, s_face_toast_pending, sizeof(msg));
        msg[sizeof(msg) - 1] = '\0';
        s_face_toast_pending_dirty = false;
    }
    portEXIT_CRITICAL(&s_face_toast_mux);
    /* Do not call face_toast_show(): a newer message may have been published
     * after the snapshot above and must remain dirty for the next flush. */
    if (dirty && s_face_toast) face_toast_show_raw(msg);
}

void ui_manager_show_face_toast(const char *msg)
{
    /* Face models are initialized before the display/LVGL port during boot.
     * Keep that startup status internal instead of asserting on an uncreated
     * LVGL mutex; the face page will show its fresh state when opened later. */
    if (!msg || !s_display) return;
    /* Apply immediately when LVGL is idle (important for startup failures,
     * where no preview frame may arrive to perform the deferred flush). */
    bool applied = false;
    if (lvgl_port_lock(0)) {
        if (s_face_toast) {
            face_toast_show(msg);
            applied = true;
        }
        lvgl_port_unlock();
        if (applied) return;
    }
    /* Results that arrive after the page was closed must not reappear when it
     * is opened later. */
    /* Detection runs on Core1.  Publish text without waiting up to 200 ms for
     * LVGL; the preview/UI owner applies the latest state on its next frame.
     * Check visibility and publish under one state->toast transaction so hide
     * cannot clear the queue between the check and this write. */
    portENTER_CRITICAL(&s_face_popup_state_mux);
    if (!s_face_popup_visible) {
        portEXIT_CRITICAL(&s_face_popup_state_mux);
        return;
    }
    portENTER_CRITICAL(&s_face_toast_mux);
    strncpy(s_face_toast_pending, msg, sizeof(s_face_toast_pending) - 1);
    s_face_toast_pending[sizeof(s_face_toast_pending) - 1] = '\0';
    s_face_toast_pending_dirty = true;
    portEXIT_CRITICAL(&s_face_toast_mux);
    portEXIT_CRITICAL(&s_face_popup_state_mux);
}

static void on_face_list_click(lv_event_t *e)
{
    (void)e;
    if (!s_face_list_cont) return;
    if (lv_obj_has_flag(s_face_list_cont, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_remove_flag(s_face_list_cont, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_face_list_cont, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_manager_show_face_popup(ui_face_popup_cb_t cb)
{
    if (!s_display) return;
    s_face_popup_cb = cb;

    if (!lvgl_port_lock(200)) return;

    if (s_face_popup) {
        portENTER_CRITICAL(&s_face_popup_state_mux);
        s_face_popup_visible = false;
        portEXIT_CRITICAL(&s_face_popup_state_mux);
        lv_obj_del(s_face_popup);
        s_face_popup = NULL;
    }

    const int32_t CAM_W = 360;
    const int32_t PANEL_X = CAM_W;
    const int32_t PANEL_W = 1024 - PANEL_X;

    s_face_popup = lv_obj_create(lv_display_get_screen_active(s_display));
    lv_obj_set_pos(s_face_popup, 0, 0);
    lv_obj_set_size(s_face_popup, 1024, 600);
    lv_obj_set_style_bg_color(s_face_popup, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_face_popup, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_face_popup, 0, 0);
    lv_obj_set_style_radius(s_face_popup, 0, 0);
    lv_obj_remove_flag(s_face_popup, LV_OBJ_FLAG_SCROLLABLE);

    s_face_popup_camera = lv_obj_create(s_face_popup);
    lv_obj_set_pos(s_face_popup_camera, 0, 0);
    lv_obj_set_size(s_face_popup_camera, CAM_W, 600);
    lv_obj_set_style_bg_color(s_face_popup_camera, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_face_popup_camera, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_face_popup_camera, 0, 0);
    lv_obj_set_style_radius(s_face_popup_camera, 0, 0);
    lv_obj_remove_flag(s_face_popup_camera, LV_OBJ_FLAG_SCROLLABLE);

    s_face_popup_img = lv_image_create(s_face_popup_camera);
    lv_image_set_inner_align(s_face_popup_img, LV_IMAGE_ALIGN_COVER);
    lv_obj_set_pos(s_face_popup_img, 0, 0);
    lv_obj_set_size(s_face_popup_img, CAM_W, 600);
    lv_obj_clear_flag(s_face_popup_img, LV_OBJ_FLAG_CLICKABLE);
    if (s_camera_img_active) lv_image_set_src(s_face_popup_img, &s_camera_img_dsc);

    s_face_popup_box = lv_obj_create(s_face_popup_camera);
    lv_obj_remove_flag(s_face_popup_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_face_popup_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(s_face_popup_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_face_popup_box, 4, 0);
    lv_obj_set_style_radius(s_face_popup_box, 2, 0);
    lv_obj_add_flag(s_face_popup_box, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *panel = lv_obj_create(s_face_popup);
    lv_obj_set_pos(panel, PANEL_X, 0);
    lv_obj_set_size(panel, PANEL_W, 600);
    lv_obj_set_style_bg_color(panel, COLOR_TITLE_BG, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_radius(panel, 0, 0);
    lv_obj_set_style_pad_all(panel, 18, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(panel);
    lv_label_set_text(title, "身份准入，ESP-WHO");
    lv_obj_set_style_text_color(title, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(title, &lv_font_chinese_20, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 4);

    lv_obj_t *sub = lv_label_create(panel);
    lv_label_set_text(sub, "本地人脸识别与门禁控制");
    lv_obj_set_style_text_color(sub, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(sub, &lv_font_chinese_16, 0);
    lv_obj_align(sub, LV_ALIGN_TOP_LEFT, 0, 36);

    s_face_popup_status = lv_label_create(panel);
    lv_label_set_text(s_face_popup_status, "识别就绪：未注册人脸请点击注册");
    lv_obj_set_size(s_face_popup_status, PANEL_W - 36, 72);
    lv_label_set_long_mode(s_face_popup_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(s_face_popup_status, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(s_face_popup_status, &lv_font_chinese_16, 0);
    lv_obj_set_style_bg_color(s_face_popup_status, lv_color_hex(0x081526), 0);
    lv_obj_set_style_bg_opa(s_face_popup_status, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_face_popup_status, 12, 0);
    lv_obj_set_style_radius(s_face_popup_status, 10, 0);
    lv_obj_align(s_face_popup_status, LV_ALIGN_TOP_LEFT, 0, 76);
    s_face_toast = s_face_popup_status;

    const char *labels[] = {"验证身份", "关闭界面"};
    lv_event_cb_t cbs[] = {
        on_face_verify_click,
        on_face_popup_close,
    };
    lv_color_t colors[] = {COLOR_SUCCESS, COLOR_DANGER};
    const int32_t btn_w = (PANEL_W - 54) / 2;
    const int32_t btn_h = 70;
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *btn = lv_btn_create(panel);
        lv_obj_set_pos(btn, i * (btn_w + 18), 168);
        lv_obj_set_size(btn, btn_w, btn_h);
        lv_obj_set_style_bg_color(btn, colors[i], 0);
        lv_obj_set_style_bg_opa(btn, 230, 0);
        lv_obj_set_style_border_color(btn, COLOR_BORDER, 0);
        lv_obj_set_style_border_width(btn, 0, 0);
        lv_obj_set_style_radius(btn, 9, 0);
        lv_obj_add_event_cb(btn, cbs[i], LV_EVENT_CLICKED, NULL);
        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, labels[i]);
        lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
        lv_obj_set_style_text_font(lbl, &lv_font_chinese_16, 0);
        lv_obj_center(lbl);
    }

    lv_obj_t *reg_title = lv_label_create(panel);
    lv_label_set_text(reg_title, "注册区");
    lv_obj_set_style_text_color(reg_title, COLOR_ACCENT, 0);
    lv_obj_set_style_text_font(reg_title, &lv_font_chinese_16, 0);
    lv_obj_align(reg_title, LV_ALIGN_TOP_LEFT, 0, 266);

    lv_obj_t *reg_btn = lv_btn_create(panel);
    lv_obj_set_pos(reg_btn, 0, 296);
    lv_obj_set_size(reg_btn, PANEL_W - 36, 64);
    lv_obj_set_style_bg_color(reg_btn, COLOR_PRIMARY, 0);
    lv_obj_set_style_radius(reg_btn, 10, 0);
    lv_obj_add_event_cb(reg_btn, on_face_register_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *reg_lbl = lv_label_create(reg_btn);
    lv_label_set_text(reg_lbl, "采集注册 / 输入姓名");
    lv_obj_set_style_text_color(reg_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_font(reg_lbl, &lv_font_chinese_16, 0);
    lv_obj_center(reg_lbl);

    lv_obj_t *hint = lv_label_create(panel);
    lv_label_set_text(hint, "点击上方按钮弹出注册窗口；下方列表可删除误注册样本。");
    lv_obj_set_size(hint, PANEL_W - 36, 44);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(hint, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(hint, &lv_font_chinese_16, 0);
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, 0, 374);

    s_face_list_cont = lv_obj_create(panel);
    lv_obj_set_pos(s_face_list_cont, 0, 430);
    lv_obj_set_size(s_face_list_cont, PANEL_W - 36, 142);
    lv_obj_set_style_bg_color(s_face_list_cont, COLOR_SURFACE, 0);
    lv_obj_set_style_bg_opa(s_face_list_cont, 210, 0);
    lv_obj_set_style_border_color(s_face_list_cont, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(s_face_list_cont, 1, 0);
    lv_obj_set_style_radius(s_face_list_cont, 10, 0);
    lv_obj_set_style_pad_all(s_face_list_cont, 10, 0);
    lv_obj_set_flex_flow(s_face_list_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollbar_mode(s_face_list_cont, LV_SCROLLBAR_MODE_AUTO);

    s_face_count_label = NULL;

    /* Publish visibility only after every object used by the camera and
     * detector tasks has been created. */
    portENTER_CRITICAL(&s_face_popup_state_mux);
    s_face_popup_visible = true;
    portEXIT_CRITICAL(&s_face_popup_state_mux);

    lvgl_port_unlock();
    ESP_LOGI(TAG, "FACE ID split view shown: camera left, control panel right");
}
static void face_list_apply_locked(const char *users, int count)
{
    if (!s_face_list_cont || !s_face_popup) return;

    if (s_face_count_label)
        lv_label_set_text_fmt(s_face_count_label, "用户：%d", count);

    lv_obj_clean(s_face_list_cont);

    lv_obj_t *hdr = lv_label_create(s_face_list_cont);
    lv_label_set_text_fmt(hdr, "已注册用户：%d", count);
    lv_obj_set_style_text_color(hdr, COLOR_ACCENT, 0);
    lv_obj_set_style_text_font(hdr, &lv_font_chinese_16, 0);

    if (users && users[0]) {
        char buf[256];
        strncpy(buf, users, sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';
        char *token = strtok(buf, ",");
        while (token) {
            while (*token == ' ') token++;
            if (!*token) { token = strtok(NULL, ","); continue; }

            lv_obj_t *row = lv_obj_create(s_face_list_cont);
            lv_obj_set_size(row, 590, 38);
            lv_obj_set_style_bg_color(row, COLOR_SURFACE, 0);
            lv_obj_set_style_border_width(row, 0, 0);
            lv_obj_set_style_pad_all(row, 2, 0);
            lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t *nl = lv_label_create(row);
            lv_label_set_text(nl, token);
            lv_obj_set_style_text_color(nl, COLOR_TEXT, 0);
            lv_obj_set_style_text_font(nl, &lv_font_chinese_16, 0);
            lv_obj_set_width(nl, 500);
            lv_obj_align(nl, LV_ALIGN_LEFT_MID, 8, 0);

            lv_obj_t *db = lv_btn_create(row);
            lv_obj_set_size(db, 54, 30);
            lv_obj_align(db, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(db, COLOR_DANGER, 0);
            lv_obj_set_style_radius(db, 4, 0);
            lv_obj_t *dl = lv_label_create(db);
            lv_label_set_text(dl, "删");
            lv_obj_set_style_text_color(dl, lv_color_white(), 0);
            lv_obj_set_style_text_font(dl, &lv_font_chinese_16, 0);
            lv_obj_center(dl);

            char *uname = malloc(strlen(token) + 1);
            if (uname) {
                strcpy(uname, token);
                lv_obj_add_event_cb(db, on_face_delete_user, LV_EVENT_CLICKED, uname);
                lv_obj_add_event_cb(db, on_face_delete_user_cleanup, LV_EVENT_DELETE, uname);
            }
            token = strtok(NULL, ",");
        }
    }
}

static void face_list_flush_locked(void)
{
    if (!s_face_list_cont || !s_face_popup) return;

    char users[256];
    int count;
    portENTER_CRITICAL(&s_face_list_mux);
    if (!s_face_list_dirty) {
        portEXIT_CRITICAL(&s_face_list_mux);
        return;
    }
    memcpy(users, s_face_pending_users, sizeof(users));
    users[sizeof(users) - 1] = '\0';
    count = s_face_pending_count;
    s_face_list_dirty = false;
    portEXIT_CRITICAL(&s_face_list_mux);

    face_list_apply_locked(users, count);
}

void ui_manager_update_face_list(const char *users, int count)
{
    portENTER_CRITICAL(&s_face_list_mux);
    if (users) {
        strncpy(s_face_pending_users, users, sizeof(s_face_pending_users) - 1);
        s_face_pending_users[sizeof(s_face_pending_users) - 1] = '\0';
    } else {
        s_face_pending_users[0] = '\0';
    }
    s_face_pending_count = count;
    s_face_list_dirty = true;
    portEXIT_CRITICAL(&s_face_list_mux);
}

void ui_manager_hide_face_popup(void)
{
    if (!s_face_popup) return;
    if (!lvgl_port_lock(200)) return;
    /* Stop cross-core producers and clear their queue atomically before
     * invalidating any LVGL object pointer.  The shared lock order is always
     * popup-state -> toast. */
    portENTER_CRITICAL(&s_face_popup_state_mux);
    s_face_popup_visible = false;
    portENTER_CRITICAL(&s_face_toast_mux);
    s_face_toast_pending_dirty = false;
    s_face_toast_pending[0] = '\0';
    portEXIT_CRITICAL(&s_face_toast_mux);
    portENTER_CRITICAL(&s_face_box_mux);
    s_cached_box.visible = false;
    s_cached_box.dirty = false;
    portEXIT_CRITICAL(&s_face_box_mux);
    portEXIT_CRITICAL(&s_face_popup_state_mux);
    lv_obj_del(s_face_popup);
    s_face_popup = NULL;
    s_face_keyboard = NULL;
    s_face_ta = NULL;
    s_face_count_label = NULL;
    s_face_list_cont = NULL;
    s_face_toast = NULL;
    s_face_popup_camera = NULL;
    s_face_popup_img = NULL;
    s_face_popup_box = NULL;
    s_face_popup_status = NULL;
    lvgl_port_unlock();
}

bool ui_manager_is_face_popup_visible(void)
{
    bool visible;
    portENTER_CRITICAL(&s_face_popup_state_mux);
    visible = s_face_popup_visible;
    portEXIT_CRITICAL(&s_face_popup_state_mux);
    return visible;
}

/* ── 门禁结果覆盖层（显示在摄像头预览区上方） ── */
void ui_manager_show_access_result(bool granted, const char *info)
{
    if (!s_display) return;
    if (!lvgl_port_lock(200)) return;

    /* 清除旧覆盖层 */
    if (s_access_overlay) {
        lv_obj_del(s_access_overlay);
        s_access_overlay = NULL;
    }

    lv_obj_t *scr = lv_display_get_screen_active(s_display);

    /* 覆盖在摄像头预览区 */
    s_access_overlay = lv_obj_create(scr);
    if (s_face_popup_camera) {
        lv_obj_set_pos(s_access_overlay, 32, 230);
        lv_obj_set_size(s_access_overlay, 296, 130);
    } else {
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
        lv_obj_set_pos(s_access_overlay, 6, 46);
        lv_obj_set_size(s_access_overlay, 210, 370);
#else
        lv_obj_set_pos(s_access_overlay, 6, 46);
        lv_obj_set_size(s_access_overlay, 644, 364);
#endif
    }
    lv_obj_set_style_border_width(s_access_overlay, 3, 0);
    lv_obj_set_style_radius(s_access_overlay, 6, 0);
    lv_obj_remove_flag(s_access_overlay, LV_OBJ_FLAG_SCROLLABLE);

    lv_color_t bg, border;
    const char *prefix;
    if (granted) {
        bg = lv_color_hex(0x1b5e20);
        border = COLOR_SUCCESS;
        prefix = LV_SYMBOL_OK " 门禁通过";
    } else if (info && strstr(info, "No Face")) {
        bg = lv_color_hex(0x4e342e);
        border = COLOR_WARNING;
        prefix = LV_SYMBOL_WARNING " 未检测到人脸";
    } else {
        bg = lv_color_hex(0x4a1525);
        border = COLOR_DANGER;
        prefix = LV_SYMBOL_CLOSE " 门禁拒绝";
    }

    lv_obj_set_style_bg_color(s_access_overlay, bg, 0);
    lv_obj_set_style_bg_opa(s_access_overlay, 230, 0);
    lv_obj_set_style_border_color(s_access_overlay, border, 0);

    s_access_label = lv_label_create(s_access_overlay);
    lv_label_set_text_fmt(s_access_label, "%s\n%s", prefix, info ? info : "");
    lv_obj_set_style_text_color(s_access_label, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_access_label, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_align(s_access_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_access_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_access_label, s_face_popup_camera ? 260 : 580);
    lv_obj_align(s_access_label, LV_ALIGN_CENTER, 0, 0);

    lvgl_port_unlock();
    ESP_LOGI(TAG, "Access result: %s — %s", granted ? "YES" : "NO", info ? info : "");
}

/* ══════════════════════════════════════════════════════════════════
 * 语音对话 UI：长按检测 + 状态覆盖层
 * ══════════════════════════════════════════════════════════════════ */
static void app_voice_press_start(lv_event_t *e)
{
    (void)e;
    if (s_voice_active) {
        app_voice_press_stop(e);
        return;
    }
    ESP_LOGI(TAG, "VOICE page recording start");
    if (!s_voice_start_cb || !s_voice_start_cb()) {
        s_voice_active = false;
        s_voice_suppress_click = false;
        if (s_voice_hold_label) lv_label_set_text(s_voice_hold_label, "点按开始");
        return;
    }
    s_voice_active = true;
    s_voice_suppress_click = true;
    snprintf(s_ui_voice_asr, sizeof(s_ui_voice_asr), "录音中");
    snprintf(s_ui_voice_intent, sizeof(s_ui_voice_intent), "监听");
    snprintf(s_ui_voice_tool, sizeof(s_ui_voice_tool), "准备处理");
    snprintf(s_ui_voice_user, sizeof(s_ui_voice_user), "正在聆听");
    snprintf(s_ui_voice_reply, sizeof(s_ui_voice_reply), "说完停顿会自动提交，点按可手动结束。");
    if (s_voice_page_asr) lv_label_set_text(s_voice_page_asr, s_ui_voice_asr);
    if (s_voice_page_intent) lv_label_set_text(s_voice_page_intent, s_ui_voice_intent);
    if (s_voice_page_tool) lv_label_set_text(s_voice_page_tool, s_ui_voice_tool);
    if (s_voice_page_user) lv_label_set_text(s_voice_page_user, s_ui_voice_user);
    if (s_voice_page_reply) lv_label_set_text(s_voice_page_reply, s_ui_voice_reply);
    if (s_voice_hold_label) lv_label_set_text(s_voice_hold_label, "点按可结束");
}

static void app_voice_press_stop(lv_event_t *e)
{
    (void)e;
    if (!s_voice_active) return;
    ESP_LOGI(TAG, "VOICE page recording stop");
    s_voice_active = false;
    s_voice_suppress_click = false;
    snprintf(s_ui_voice_asr, sizeof(s_ui_voice_asr), "已录音");
    snprintf(s_ui_voice_intent, sizeof(s_ui_voice_intent), "识别中");
    snprintf(s_ui_voice_tool, sizeof(s_ui_voice_tool), "语音识别");
    if (s_voice_page_asr) lv_label_set_text(s_voice_page_asr, s_ui_voice_asr);
    if (s_voice_page_intent) lv_label_set_text(s_voice_page_intent, s_ui_voice_intent);
    if (s_voice_page_tool) lv_label_set_text(s_voice_page_tool, s_ui_voice_tool);
    if (s_voice_hold_label) lv_label_set_text(s_voice_hold_label, "点按开始");
    if (s_voice_stop_cb) s_voice_stop_cb();
}

static void app_voice_toggle(lv_event_t *e)
{
    if (s_voice_active) {
        app_voice_press_stop(e);
    } else {
        app_voice_press_start(e);
    }
}

/* VOICE_QUERY 按钮长按事件 */
static void on_voice_long_press(lv_event_t *e)
{
    (void)e;
    ESP_LOGI(TAG, "VOICE_QUERY long press detected");
    if (s_voice_start_cb && s_voice_start_cb()) {
        s_voice_active = true;
        s_voice_suppress_click = true;
    }
}

/* VOICE_QUERY 按钮释放事件 */
static void on_voice_released(lv_event_t *e)
{
    if (s_voice_active) {
        ESP_LOGI(TAG, "VOICE_QUERY released — stopping recording");
        s_voice_active = false;
        if (s_voice_stop_cb) s_voice_stop_cb();
    }
}

void ui_manager_set_voice_longpress_cb(ui_voice_start_cb_t start_cb,
                                       ui_voice_stop_cb_t stop_cb)
{
    s_voice_start_cb = start_cb;
    s_voice_stop_cb  = stop_cb;

    /* 给 VOICE_QUERY 按钮（索引3）加长按和释放事件 */
    if (s_btns[BTN_VOICE_QUERY]) {
        lv_obj_add_event_cb(s_btns[BTN_VOICE_QUERY], on_voice_long_press,
                            LV_EVENT_LONG_PRESSED, NULL);
        lv_obj_add_event_cb(s_btns[BTN_VOICE_QUERY], on_voice_released,
                            LV_EVENT_RELEASED, NULL);
        ESP_LOGI(TAG, "VOICE_QUERY long-press callbacks registered");
    }
}

void ui_manager_set_voice_cancel_cb(ui_voice_cancel_cb_t cancel_cb)
{
    s_voice_cancel_cb = cancel_cb;
}

void ui_manager_begin_wake_voice_recording(void)
{
    s_voice_active = true;
    s_voice_suppress_click = true;
    snprintf(s_ui_voice_asr, sizeof(s_ui_voice_asr), "录音中");
    snprintf(s_ui_voice_intent, sizeof(s_ui_voice_intent), "已唤醒");
    snprintf(s_ui_voice_tool, sizeof(s_ui_voice_tool), "等待指令");
    snprintf(s_ui_voice_user, sizeof(s_ui_voice_user), "你好小安");
    snprintf(s_ui_voice_reply, sizeof(s_ui_voice_reply), "我在，请说；说完停顿自动提交。");

    if (!s_display || !lvgl_port_lock(200)) return;
    if (s_voice_page_asr) lv_label_set_text(s_voice_page_asr, s_ui_voice_asr);
    if (s_voice_page_intent) lv_label_set_text(s_voice_page_intent, s_ui_voice_intent);
    if (s_voice_page_tool) lv_label_set_text(s_voice_page_tool, s_ui_voice_tool);
    if (s_voice_page_user) lv_label_set_text(s_voice_page_user, s_ui_voice_user);
    if (s_voice_page_reply) lv_label_set_text(s_voice_page_reply, s_ui_voice_reply);
    if (s_voice_hold_label) lv_label_set_text(s_voice_hold_label, "点按可结束");
    lvgl_port_unlock();
}

void ui_manager_cancel_voice_recording(void)
{
    s_voice_active = false;
    s_voice_suppress_click = false;
    snprintf(s_ui_voice_asr, sizeof(s_ui_voice_asr), "已取消");
    snprintf(s_ui_voice_intent, sizeof(s_ui_voice_intent), "待命");
    snprintf(s_ui_voice_tool, sizeof(s_ui_voice_tool), "等待任务");

    if (!s_display || !lvgl_port_lock(200)) return;
    if (s_voice_page_asr) lv_label_set_text(s_voice_page_asr, s_ui_voice_asr);
    if (s_voice_page_intent) lv_label_set_text(s_voice_page_intent, s_ui_voice_intent);
    if (s_voice_page_tool) lv_label_set_text(s_voice_page_tool, s_ui_voice_tool);
    if (s_voice_hold_label) lv_label_set_text(s_voice_hold_label, "点按开始");
    lvgl_port_unlock();
}

void ui_manager_finish_voice_recording(void)
{
    if (!s_voice_active) return;
    s_voice_active = false;
    s_voice_suppress_click = false;
    snprintf(s_ui_voice_asr, sizeof(s_ui_voice_asr), "已录音");
    snprintf(s_ui_voice_intent, sizeof(s_ui_voice_intent), "识别中");
    snprintf(s_ui_voice_tool, sizeof(s_ui_voice_tool), "语音识别");

    if (s_display && lvgl_port_lock(200)) {
        if (s_voice_page_asr) lv_label_set_text(s_voice_page_asr, s_ui_voice_asr);
        if (s_voice_page_intent) lv_label_set_text(s_voice_page_intent, s_ui_voice_intent);
        if (s_voice_page_tool) lv_label_set_text(s_voice_page_tool, s_ui_voice_tool);
        if (s_voice_hold_label) lv_label_set_text(s_voice_hold_label, "点按开始");
        lvgl_port_unlock();
    }
    if (s_voice_stop_cb) s_voice_stop_cb();
}

static void voice_overlay_clicked(lv_event_t *e)
{
    if (s_voice_active) app_voice_press_stop(e);
}

void ui_manager_show_voice_status(const char *status_text)
{
    if (!s_display) return;
    if (!lvgl_port_lock(200)) return;

    /* 清除旧覆盖层 */
    if (s_voice_overlay) {
        lv_obj_del(s_voice_overlay);
        s_voice_overlay = NULL;
        s_voice_label   = NULL;
    }

    if (!status_text) {
        lvgl_port_unlock();
        return;
    }

    lv_obj_t *scr = lv_display_get_screen_active(s_display);

    /* 半透明覆盖层（底部按钮栏上方） */
    s_voice_overlay = lv_obj_create(scr);
    lv_obj_set_pos(s_voice_overlay, 0, 380);
    lv_obj_set_size(s_voice_overlay, 1024, 140);
    lv_obj_set_style_bg_color(s_voice_overlay, lv_color_hex(0x0a1628), 0);
    lv_obj_set_style_bg_opa(s_voice_overlay, 230, 0);
    lv_obj_set_style_border_width(s_voice_overlay, 0, 0);
    lv_obj_set_style_radius(s_voice_overlay, 0, 0);
    lv_obj_remove_flag(s_voice_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_voice_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_voice_overlay, voice_overlay_clicked,
                        LV_EVENT_CLICKED, NULL);

    s_voice_label = lv_label_create(s_voice_overlay);
    lv_label_set_text(s_voice_label, status_text);
    lv_obj_set_style_text_color(s_voice_label, COLOR_ACCENT, 0);
    lv_obj_set_style_text_font(s_voice_label, &lv_font_chinese_16, 0);
    lv_obj_align(s_voice_label, LV_ALIGN_CENTER, 0, 0);

    lvgl_port_unlock();
    ESP_LOGI(TAG, "Voice status: %s", status_text);
}

/* ══════════════════════════════════════════════════════════════════
 * Demo 弹窗
 * ══════════════════════════════════════════════════════════════════ */
static lv_obj_t         *s_demo_popup  = NULL;
static ui_demo_popup_cb_t s_demo_cb    = NULL;

static void demo_popup_close(void)
{
    if (!s_demo_popup) return;
    lv_obj_del(s_demo_popup);
    s_demo_popup = NULL;
}

static void on_demo_btn_click(lv_event_t *e)
{
    ui_demo_choice_t choice = (ui_demo_choice_t)(intptr_t)lv_event_get_user_data(e);
    ui_demo_popup_cb_t cb = s_demo_cb;
    demo_popup_close();
    if (cb) cb(choice);
}

void ui_manager_show_demo_popup(ui_demo_popup_cb_t cb)
{
    if (!s_display) return;
    s_demo_cb = cb;

    if (!lvgl_port_lock(200)) return;

    /* 全屏半透明遮罩 */
    s_demo_popup = lv_obj_create(lv_display_get_screen_active(s_display));
    lv_obj_set_pos(s_demo_popup, 0, 0);
    lv_obj_set_size(s_demo_popup, 1024, 600);
    lv_obj_set_style_bg_color(s_demo_popup, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_demo_popup, 210, 0);
    lv_obj_set_style_border_width(s_demo_popup, 0, 0);
    lv_obj_set_style_radius(s_demo_popup, 0, 0);
    lv_obj_remove_flag(s_demo_popup, LV_OBJ_FLAG_SCROLLABLE);

    /* 中心卡片 */
    lv_obj_t *card = lv_obj_create(s_demo_popup);
    lv_obj_set_size(card, 480, 300);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(card, COLOR_SURFACE, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0xe67e22), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* 标题 */
    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, LV_SYMBOL_WARNING "  DEMO MODE — Select Scenario");
    lv_obj_set_style_text_color(title, lv_color_hex(0xe67e22), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

    /* 关闭按钮 */
    lv_obj_t *btn_x = lv_btn_create(card);
    lv_obj_set_size(btn_x, 32, 32);
    lv_obj_align(btn_x, LV_ALIGN_TOP_RIGHT, -8, 6);
    lv_obj_set_style_bg_color(btn_x, COLOR_DANGER, 0);
    lv_obj_set_style_radius(btn_x, 4, 0);
    lv_obj_add_event_cb(btn_x, on_demo_btn_click, LV_EVENT_CLICKED,
                        (void *)(intptr_t)DEMO_CANCEL);
    lv_obj_t *lbl_x = lv_label_create(btn_x);
    lv_label_set_text(lbl_x, "X");
    lv_obj_set_style_text_color(lbl_x, lv_color_white(), 0);
    lv_obj_center(lbl_x);

    /* 4 个场景按钮，纵向排列 */
    static const struct { const char *label; ui_demo_choice_t choice; } scenarios[] = {
        { LV_SYMBOL_WARNING " Yellow Warning  CO2 High + Smoke",  DEMO_YELLOW_WARN },
        { LV_SYMBOL_BELL    " Red Alarm + VLM  Extreme Gas",      DEMO_RED_ALARM   },
        { LV_SYMBOL_OK      " Reset Normal  Clear all alerts",    DEMO_NORMAL      },
    };

    lv_color_t btn_colors[] = {
        lv_color_hex(0xf39c12),  /* 黄 */
        lv_color_hex(0xe74c3c),  /* 红 */
        lv_color_hex(0x27ae60),  /* 绿 */
    };

    for (int i = 0; i < 3; i++) {
        lv_obj_t *btn = lv_btn_create(card);
        lv_obj_set_pos(btn, 20, 52 + i * 74);
        lv_obj_set_size(btn, 440, 60);
        lv_obj_set_style_bg_color(btn, btn_colors[i], 0);
        lv_obj_set_style_radius(btn, 8, 0);
        lv_obj_add_event_cb(btn, on_demo_btn_click, LV_EVENT_CLICKED,
                            (void *)(intptr_t)scenarios[i].choice);

        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, scenarios[i].label);
        lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_center(lbl);
    }

    lvgl_port_unlock();
    ESP_LOGI(TAG, "Demo popup shown");
}

/* ══════════════════════════════════════════════════════════════════
 * 画面调节弹窗（环境光自适应：屏上微调 tone-map 白平衡 + 高光压制）
 * ══════════════════════════════════════════════════════════════════ */
void ui_manager_set_cam_tune_cb(ui_cam_tune_cb_t cb) { s_cam_tune_cb = cb; }
void ui_manager_set_cam_tune_save_cb(ui_cam_tune_save_cb_t cb) { s_cam_tune_save_cb = cb; }

void ui_manager_set_cam_tune_values(int wb_r, int wb_g, int wb_b, int hilight)
{
    s_tune_val[0] = wb_r;
    s_tune_val[1] = wb_g;
    s_tune_val[2] = wb_b;
    s_tune_val[3] = hilight;
}

static void tune_popup_close(void)
{
    if (!s_tune_popup) return;
    lv_obj_del(s_tune_popup);
    s_tune_popup = NULL;
    for (int i = 0; i < 4; i++) s_tune_val_lbl[i] = NULL;
    /* 关窗时存一次 NVS（掉电不丢），避免拖滑块期间狂写 flash */
    if (s_cam_tune_save_cb) s_cam_tune_save_cb();
}

static void on_tune_close(lv_event_t *e)
{
    (void)e;
    tune_popup_close();
}

static void on_tune_slider(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx > 3) return;
    lv_obj_t *sl = (lv_obj_t *)lv_event_get_target(e);
    s_tune_val[idx] = (int)lv_slider_get_value(sl);
    if (s_tune_val_lbl[idx])
        lv_label_set_text_fmt(s_tune_val_lbl[idx], "%d", s_tune_val[idx]);
    if (s_cam_tune_cb)
        s_cam_tune_cb(s_tune_val[0], s_tune_val[1], s_tune_val[2], s_tune_val[3]);
}

static void on_tune_reset(lv_event_t *e)
{
    (void)e;
    const int def[4] = {
        CFG_CAM_WB_R_PCT, CFG_CAM_WB_G_PCT, CFG_CAM_WB_B_PCT, CFG_CAM_HILIGHT_PCT
    };
    /* 重开弹窗最省事，但这里直接重置当前控件，避免闪烁 */
    for (int i = 0; i < 4; i++) s_tune_val[i] = def[i];
    if (s_cam_tune_cb)
        s_cam_tune_cb(s_tune_val[0], s_tune_val[1], s_tune_val[2], s_tune_val[3]);
    tune_popup_close();
    ui_manager_show_cam_tune_popup();   /* 用复位后的值重建滑条 */
}

static void on_cam_cfg_click(lv_event_t *e)
{
    (void)e;
    ui_manager_show_cam_tune_popup();
}

void ui_manager_show_cam_tune_popup(void)
{
    if (!s_display || s_tune_popup) return;   /* 已开则忽略 */
    if (!lvgl_port_lock(200)) return;

    /* 全屏半透明遮罩 */
    s_tune_popup = lv_obj_create(lv_display_get_screen_active(s_display));
    lv_obj_set_pos(s_tune_popup, 0, 0);
    lv_obj_set_size(s_tune_popup, 1024, 600);
    lv_obj_set_style_bg_color(s_tune_popup, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_tune_popup, 210, 0);
    lv_obj_set_style_border_width(s_tune_popup, 0, 0);
    lv_obj_set_style_radius(s_tune_popup, 0, 0);
    lv_obj_remove_flag(s_tune_popup, LV_OBJ_FLAG_SCROLLABLE);

    /* 中心卡片 */
    lv_obj_t *card = lv_obj_create(s_tune_popup);
    lv_obj_set_size(card, 500, 400);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(card, COLOR_SURFACE, 0);
    lv_obj_set_style_border_color(card, COLOR_ACCENT, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* 标题 */
    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS "  IMAGE TUNE (ambient light)");
    lv_obj_set_style_text_color(title, COLOR_ACCENT, 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 4, 4);

    /* 关闭按钮 */
    lv_obj_t *btn_x = lv_btn_create(card);
    lv_obj_set_size(btn_x, 32, 32);
    lv_obj_align(btn_x, LV_ALIGN_TOP_RIGHT, -4, 0);
    lv_obj_set_style_bg_color(btn_x, COLOR_DANGER, 0);
    lv_obj_set_style_radius(btn_x, 4, 0);
    lv_obj_add_event_cb(btn_x, on_tune_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_x = lv_label_create(btn_x);
    lv_label_set_text(lbl_x, "X");
    lv_obj_set_style_text_color(lbl_x, lv_color_white(), 0);
    lv_obj_center(lbl_x);

    /* 4 个滑条：R / G / B 增益（30~300）+ 高光压制（20~100） */
    static const char *names[4] = { "Red gain", "Green gain", "Blue gain", "Highlight" };
    const int mn[4] = { 30, 30, 30, 20 };
    const int mx[4] = { 300, 300, 300, 100 };
    const lv_color_t bar[4] = {
        lv_color_hex(0xe74c3c), lv_color_hex(0x27ae60),
        lv_color_hex(0x3498db), lv_color_hex(0xf1c40f)
    };

    for (int i = 0; i < 4; i++) {
        int y = 44 + i * 64;

        lv_obj_t *nm = lv_label_create(card);
        lv_label_set_text(nm, names[i]);
        lv_obj_set_style_text_color(nm, lv_color_white(), 0);
        lv_obj_set_style_text_font(nm, &lv_font_montserrat_14, 0);
        lv_obj_set_pos(nm, 6, y);

        s_tune_val_lbl[i] = lv_label_create(card);
        lv_label_set_text_fmt(s_tune_val_lbl[i], "%d", s_tune_val[i]);
        lv_obj_set_style_text_color(s_tune_val_lbl[i], COLOR_ACCENT, 0);
        lv_obj_set_style_text_font(s_tune_val_lbl[i], &lv_font_montserrat_14, 0);
        lv_obj_align(s_tune_val_lbl[i], LV_ALIGN_TOP_RIGHT, -8, y);

        lv_obj_t *sl = lv_slider_create(card);
        lv_obj_set_size(sl, 452, 10);
        lv_obj_set_pos(sl, 6, y + 26);
        lv_slider_set_range(sl, mn[i], mx[i]);
        lv_slider_set_value(sl, s_tune_val[i], LV_ANIM_OFF);
        lv_obj_set_style_bg_color(sl, bar[i], LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(sl, bar[i], LV_PART_KNOB);
        lv_obj_add_event_cb(sl, on_tune_slider, LV_EVENT_VALUE_CHANGED,
                            (void *)(intptr_t)i);
    }

    /* 复位（恢复编译期默认 WB/高光） */
    lv_obj_t *btn_rst = lv_btn_create(card);
    lv_obj_set_size(btn_rst, 120, 36);
    lv_obj_align(btn_rst, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_bg_color(btn_rst, COLOR_ACCENT, 0);
    lv_obj_set_style_radius(btn_rst, 6, 0);
    lv_obj_add_event_cb(btn_rst, on_tune_reset, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_rst = lv_label_create(btn_rst);
    lv_label_set_text(lbl_rst, "Reset");
    lv_obj_set_style_text_color(lbl_rst, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_rst, &lv_font_montserrat_14, 0);
    lv_obj_center(lbl_rst);

    lvgl_port_unlock();
    ESP_LOGI(TAG, "Cam tune popup shown (R/G/B/HI=%d/%d/%d/%d)",
             s_tune_val[0], s_tune_val[1], s_tune_val[2], s_tune_val[3]);
}



