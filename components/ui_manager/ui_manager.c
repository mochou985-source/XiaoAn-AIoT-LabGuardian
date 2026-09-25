/* ================================================================
 * ui_manager - XiaoAn safety supervision, guidance and camera UI
 * ================================================================
 * Device dashboard with the original charcoal-gray LVGL palette.
 * Evidence state stays independent of decorative blue/teal accents.
 *
 * Hardware init (MIPI DSI, EK79007, GT911) preserved from
 * the original LabGuardian dashboard.
 * ================================================================ */

#include "ui_manager.h"
#include "ui_touch_io.h"
#include "ui_touch_sample.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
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
#include "src/misc/cache/instance/lv_image_cache.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <limits.h>

LV_FONT_DECLARE(lv_font_chinese_16);
LV_FONT_DECLARE(lv_font_chinese_20);

static const char *TAG = "UIMgr";

/* ══════════════════════════════════════════════════════════════════
 * Layout constants (1024×600)
 * ══════════════════════════════════════════════════════════════════ */
#define SCREEN_W            1024
#define SCREEN_H            600

#define STATUS_BAR_H        54
#define ALERT_BAR_H         0       /* hidden when no alert */
#define BOTTOM_BAR_H        72
#define CHAT_AREA_Y         (STATUS_BAR_Y + STATUS_BAR_H)
#define CHAT_AREA_H         (SCREEN_H - STATUS_BAR_H - BOTTOM_BAR_H)
#define STATUS_BAR_Y        0

/* Layout: large camera on the left, assistant panel on the right.
 * Keep the LVGL image object at the same size as the supplied RGB565 buffer.
 * If the object is wider than the source, LVGL enters the software transform
 * path every frame; that showed up in crash logs as transform_rgb565a8. */
#define SIDEBAR_W           636
#define CAM_PREVIEW_W       600
#define CHAT_X              (SIDEBAR_W + 14)
#define CHAT_W              980
#define CAM_PREVIEW_Y       0
#define CAM_PREVIEW_H       350
#define SIDEBAR_STATUS_Y    (CAM_PREVIEW_H + 10)
#define SIDEBAR_STATUS_H    80

/* Chat bubble limits */
#define MAX_CHAT_MESSAGES   40
#define MAX_MSG_TEXT_LEN    512

/* ══════════════════════════════════════════════════════════════════
 * Original dark grey canvas and grey controls restored for the P4 screen.
 * Red/amber communicate risk; unknown evidence stays neutral.
 * ══════════════════════════════════════════════════════════════════ */
#define COLOR_PRIMARY_FILL lv_color_hex(0x57666d)
#define COLOR_PRIMARY_PRESSED lv_color_hex(0x3E4A50)
#define COLOR_ACCENT_FILL lv_color_hex(0x57666d)
#define COLOR_ACCENT_PRESSED lv_color_hex(0x3E4A50)
#define COLOR_BG            lv_color_hex(0x141719)
#define COLOR_SURFACE       lv_color_hex(0x202427)
#define COLOR_PRIMARY       lv_color_hex(0x57666d)
#define COLOR_PRIMARY_DARK  lv_color_hex(0xc4d0d5)
#define COLOR_PRIMARY_SOFT  lv_color_hex(0x282e32)
#define COLOR_ACCENT        lv_color_hex(0xc4d0d5)
#define COLOR_ACCENT_DARK   lv_color_hex(0xf2f4f5)
#define COLOR_ACCENT_SOFT   lv_color_hex(0x282e32)
#define COLOR_SUCCESS       lv_color_hex(0xa7c4b5)
#define COLOR_SUCCESS_SOFT  lv_color_hex(0x202427)
#define COLOR_WARNING       lv_color_hex(0xc9a96e)
#define COLOR_WARNING_SOFT  lv_color_hex(0x202427)
#define COLOR_DANGER        lv_color_hex(0xd6655f)
#define COLOR_DANGER_SOFT   lv_color_hex(0x202427)
#define COLOR_TEXT          lv_color_hex(0xf2f4f5)
#define COLOR_MUTED         lv_color_hex(0xa0a9ae)
#define COLOR_BORDER        lv_color_hex(0x394146)
#define COLOR_DISABLED_BG   lv_color_hex(0x202427)
#define COLOR_DISABLED_TEXT lv_color_hex(0x6C757B)
#define COLOR_USER_BUBBLE   lv_color_hex(0x343e43)
#define COLOR_ASST_BUBBLE   lv_color_hex(0x282e32)
#define COLOR_STATUS_BG     lv_color_hex(0x191d20)
#define COLOR_BOTTOM_BG     lv_color_hex(0x191d20)
#define COLOR_CAMERA_BG     lv_color_hex(0x111315)

/* ══════════════════════════════════════════════════════════════════
 * LCD / Touch handles (hardware, preserved from original)
 * ══════════════════════════════════════════════════════════════════ */
static esp_lcd_dsi_bus_handle_t  s_dsi_bus = NULL;
static esp_lcd_panel_io_handle_t s_dbi_io  = NULL;
static esp_lcd_panel_handle_t    s_panel   = NULL;
static lv_display_t             *s_display = NULL;
static i2c_master_bus_handle_t   s_shared_i2c_bus = NULL;
static esp_lcd_touch_handle_t    s_touch_handle = NULL;
static ui_touch_sample_t s_touch_sample;
static portMUX_TYPE s_touch_sample_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_last_lvgl_tick_us;
static portMUX_TYPE s_ui_progress_mux = portMUX_INITIALIZER_UNLOCKED;


/* ══════════════════════════════════════════════════════════════════
 * Camera image buffer (shared with face recognizer)
 * ══════════════════════════════════════════════════════════════════ */
static uint8_t       *s_camera_img_buf = NULL;
static uint32_t       s_camera_img_w = 0;
static uint32_t       s_camera_img_h = 0;
static lv_image_dsc_t s_camera_img_dsc = {0};
static bool           s_camera_img_active = false;
/* Maix scene frames go to web/AI only; no LCD image allocation. */

/* ══════════════════════════════════════════════════════════════════
 * UI widget handles - main screen
 * ══════════════════════════════════════════════════════════════════ */
static lv_obj_t *s_status_bar     = NULL;
static lv_obj_t *s_lbl_time       = NULL;
static lv_obj_t *s_lbl_wifi       = NULL;
static lv_obj_t *s_lbl_voice      = NULL;
static lv_obj_t *s_lbl_face       = NULL;

static lv_obj_t *s_alert_bar      = NULL;
static lv_obj_t *s_lbl_alert      = NULL;

static lv_obj_t *s_chat_container = NULL;  /* scrollable message area */
static lv_obj_t *s_chat_inner     = NULL;  /* flex column inside container */

static lv_obj_t *s_bottom_bar     = NULL;
static lv_obj_t *s_btn_face       = NULL;
static lv_obj_t *s_btn_voice      = NULL;
static lv_obj_t *s_btn_clear      = NULL;
static lv_obj_t *s_btn_settings   = NULL;
static lv_obj_t *s_voice_btn_lbl  = NULL;

static lv_obj_t *s_voice_overlay  = NULL;
static lv_obj_t *s_voice_overlay_lbl = NULL;

/* Sidebar: camera preview + system info */
static lv_obj_t *s_sidebar          = NULL;
static lv_obj_t *s_lbl_sys_voice   = NULL;
static lv_obj_t *s_lbl_sys_net     = NULL;

/* ══════════════════════════════════════════════════════════════════
 * Chat message storage
 * ══════════════════════════════════════════════════════════════════ */
typedef enum {
    MSG_USER = 0,
    MSG_ASSISTANT,
} msg_role_t;

typedef struct {
    msg_role_t role;
    char text[MAX_MSG_TEXT_LEN];
} chat_msg_t;

static chat_msg_t s_messages[MAX_CHAT_MESSAGES];
static int        s_msg_count = 0;
static lv_obj_t  *s_streaming_label = NULL;  /* currently streaming assistant label */

/* ══════════════════════════════════════════════════════════════════
 * Voice recording state
 * ══════════════════════════════════════════════════════════════════ */
static ui_voice_start_cb_t  s_voice_start_cb  = NULL;
static ui_voice_stop_cb_t   s_voice_stop_cb   = NULL;
static ui_voice_cancel_cb_t s_voice_cancel_cb = NULL;
static volatile bool        s_voice_active    = false;

/* ══════════════════════════════════════════════════════════════════
 * Face recognition popup state
 * ══════════════════════════════════════════════════════════════════ */
static lv_obj_t           *s_face_popup = NULL;
static lv_obj_t           *s_face_popup_camera = NULL;
static lv_obj_t           *s_face_popup_img = NULL;
static lv_obj_t           *s_face_popup_box = NULL;
static lv_obj_t           *s_face_popup_status = NULL;
static lv_obj_t           *s_face_toast = NULL;
static lv_obj_t           *s_face_list_cont = NULL;
static lv_obj_t           *s_face_count_label = NULL;
static lv_obj_t           *s_face_keyboard = NULL;
static lv_obj_t           *s_face_ta = NULL;
static lv_obj_t           *s_face_register_modal = NULL;
static ui_face_popup_cb_t  s_face_popup_cb = NULL;

/* Face box async cache */
typedef struct {
    bool     visible;
    ui_face_box_state_t state;
    int      x1, y1, x2, y2;
    uint32_t src_w, src_h;
    bool     dirty;
} face_box_cache_t;

static face_box_cache_t s_cached_box = {0};
static portMUX_TYPE     s_face_box_mux = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE     s_face_popup_state_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool    s_face_popup_visible = false;
static uint32_t         s_face_generation;

static char s_face_toast_pending[192] = "";
static bool s_face_toast_pending_dirty = false;
static uint32_t s_face_toast_generation;
static portMUX_TYPE s_face_toast_mux = portMUX_INITIALIZER_UNLOCKED;

static char s_face_pending_users[256] = "";
static int  s_face_pending_count = 0;
static bool s_face_list_dirty = false;
static portMUX_TYPE s_face_list_mux = portMUX_INITIALIZER_UNLOCKED;

/* ══════════════════════════════════════════════════════════════════
 * Helper: UTF-8 safe copy
 * ══════════════════════════════════════════════════════════════════ */
static void ui_utf8_copy(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0 || !src) return;
    size_t src_len = strlen(src);
    size_t copy_len = src_len < dst_size ? src_len : dst_size - 1;
    /* avoid cutting a multi-byte sequence */
    if (copy_len < src_len) {
        while (copy_len > 0 && ((unsigned char)src[copy_len] & 0xC0U) == 0x80U) {
            copy_len--;
        }
    }
    memcpy(dst, src, copy_len);
    dst[copy_len] = '\0';
}

/* ══════════════════════════════════════════════════════════════════
 * Custom touch read callback (same as original)
 * ══════════════════════════════════════════════════════════════════ */
static void touch_poll_task(void *arg)
{
    (void)arg;
    int64_t last_error_us = 0;
    for (;;) {
        uint16_t x = 0, y = 0;
        uint8_t count = 0;
        esp_err_t error = esp_lcd_touch_read_data(s_touch_handle);
        bool pressed = error == ESP_OK &&
            esp_lcd_touch_get_coordinates(s_touch_handle, &x, &y, NULL, &count, 1) && count > 0;
        const int64_t now_us = esp_timer_get_time();
        const ui_touch_sample_t sample = { .x=x, .y=y, .pressed=pressed,
            .valid=error == ESP_OK, .sampled_us=now_us };
        portENTER_CRITICAL(&s_touch_sample_mux);
        s_touch_sample = sample;
        portEXIT_CRITICAL(&s_touch_sample_mux);
        if (error != ESP_OK && now_us - last_error_us >= 1000000) {
            ESP_LOGW("TOUCH", "bounded read failed: %s; touch released", esp_err_to_name(error));
            last_error_us = now_us;
        }
        vTaskDelay(pdMS_TO_TICKS(error == ESP_OK ? 20 : 100));
    }
}

static void my_touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    static bool suppress_until_release;
    /* LVGL never waits for I2C. Stale samples cannot become a stuck hold. */
    ui_touch_sample_t sample;
    portENTER_CRITICAL(&s_touch_sample_mux);
    sample = s_touch_sample;
    portEXIT_CRITICAL(&s_touch_sample_mux);
    if (!ui_touch_sample_fresh(&sample, esp_timer_get_time())) {
        suppress_until_release = true;
        /* Cancel the gesture: an IO error must never synthesize CLICKED. */
        lv_indev_wait_release(indev);
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    if (suppress_until_release) {
        lv_indev_wait_release(indev);
        data->state = LV_INDEV_STATE_RELEASED;
        if (!sample.pressed) suppress_until_release = false;
        return;
    }
    if (sample.pressed) {
        data->point.x = sample.x;
        data->point.y = sample.y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

/* ══════════════════════════════════════════════════════════════════
 * Helper: create a chat bubble (label inside rounded container)
 *
 *  ┌─ 用户 ────────────────────────┐
 *  │  message text here             │
 *  └────────────────────────────────┘
 *
 *  ┌─ 助手 ────────────────────────┐
 *  │  assistant reply here          │
 *  └────────────────────────────────┘
 * ══════════════════════════════════════════════════════════════════ */
static lv_obj_t *create_chat_bubble(lv_obj_t *parent, msg_role_t role,
                                    const char *text)
{
    lv_obj_t *bubble = lv_obj_create(parent);
    lv_obj_set_width(bubble, LV_PCT(96));
    lv_obj_set_height(bubble, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(bubble, 8, 0);
    lv_obj_set_style_pad_all(bubble, 12, 0);
    lv_obj_set_style_border_width(bubble, 0, 0);
    lv_obj_set_style_bg_color(bubble, role == MSG_USER ? COLOR_USER_BUBBLE : COLOR_ASST_BUBBLE, 0);
    lv_obj_remove_flag(bubble, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bubble, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(bubble, 8, 0);
    lv_obj_t *role_label = lv_label_create(bubble);
    lv_label_set_text(role_label, role == MSG_USER ? "用户" : "小安 / 实验指导");
    lv_obj_set_style_text_color(role_label, role == MSG_USER ? COLOR_ACCENT : COLOR_ACCENT, 0);
    lv_obj_set_style_text_font(role_label, &lv_font_chinese_16, 0);
    lv_obj_t *label = lv_label_create(bubble);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_color(label, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(label, &lv_font_chinese_20, 0);
    lv_label_set_text(label, text ? text : "");
    return label;
}

/* ══════════════════════════════════════════════════════════════════
 * Build main conversational UI
 *
 *  ┌─────────────────────────────────────────────────────────┐
 *  │  标题 / WiFi / 语音 / 摄像头状态                         │
 *  ├─────────────────────────────────────────────────────────┤
 *  │                                                         │
 *  │  Chat messages scroll area                              │
 *  │                                                         │
 *  ├─────────────────────────────────────────────────────────┤
 *  │  [查看实时画面]  [点按开始对话]  [清空对话]            │
 *  └─────────────────────────────────────────────────────────┘
 * ══════════════════════════════════════════════════════════════════ */

/* ── Voice button event handlers ── */
static void on_voice_press_start(lv_event_t *e);
static void on_voice_press_stop(lv_event_t *e);
static void on_voice_click(lv_event_t *e);
static void on_face_btn_click(lv_event_t *e);
static void on_clear_btn_click(lv_event_t *e);

/* Safety-first screen, using semantic neutral surfaces inspired by shadcn.
 * This remains LVGL: no web runtime, animation workload or external fonts. */
static lv_obj_t *s_safety_page, *s_nav[3], *s_risk_title, *s_risk_source;
static lv_obj_t *s_risk_panel, *s_risk_edge, *s_risk_tag, *s_response_panel;
static lv_obj_t *s_sensor_value[5], *s_sensor_age, *s_vision_title, *s_vision_detail;
static lv_obj_t *s_pending_title, *s_next_action, *s_reset_button, *s_ack_button;
static lv_obj_t *s_voice_detail, *s_cancel_button;
static lv_obj_t *s_detail_panel, *s_detail_title, *s_detail_body;
static lv_obj_t *s_detail_content, *s_detail_ack, *s_detail_reset, *s_detail_state, *s_detail_qrcode;
static lv_obj_t *s_actuator_feedback_label;
static char s_actuator_feedback[192] = "等待操作";
static portMUX_TYPE s_actuator_feedback_mux = portMUX_INITIALIZER_UNLOCKED;
static unsigned s_detail_mode;
static char s_web_url[192];
static void web_refresh_locked(const char *url, bool force);
static unsigned s_current_page;
static ui_btn_cb_t s_button_cb;
static ui_safety_action_cb_t s_safety_action_cb;
static ui_voice_phase_t s_voice_phase;
static ui_safety_snapshot_t s_safety;
static portMUX_TYPE s_safety_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_safety_received_us;
static lv_timer_t *s_safety_timer;

static void label_safe(lv_obj_t *label, const char *text)
{
    if (!label) return;
    const char *next = text ? text : "";
    /* Stable readings do not need a redraw; age/frame labels still progress. */
    if (strcmp(lv_label_get_text(label), next) != 0) lv_label_set_text(label, next);
}

static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_pos(obj, x, y); lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, COLOR_SURFACE, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, COLOR_BORDER, 0);
    lv_obj_set_style_radius(obj, 10, 0); lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *text_at(lv_obj_t *parent, int x, int y, int w, const char *text, bool large)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_pos(label, x, y); lv_obj_set_width(label, w);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(label, large ? &lv_font_chinese_20 : &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(label, large ? COLOR_TEXT : COLOR_MUTED, 0);
    lv_obj_set_style_text_line_space(label, 5, 0);
    label_safe(label, text);
    return label;
}

static lv_obj_t *button_at(lv_obj_t *parent, int x, int y, int w, const char *label,
                           lv_event_cb_t cb, void *data)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_pos(button, x, y); lv_obj_set_size(button, w, 44);
    lv_obj_set_style_radius(button, 7, 0);
    lv_obj_set_style_bg_color(button, COLOR_USER_BUBBLE, 0);
    lv_obj_set_style_bg_color(button, COLOR_PRIMARY_SOFT, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(button, COLOR_DISABLED_BG, LV_STATE_DISABLED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_STATE_DISABLED);
    /* Override the default light-theme disabled wash on this dark surface. */
    lv_obj_set_style_recolor_opa(button, LV_OPA_TRANSP, LV_STATE_DISABLED);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_set_style_border_color(button, COLOR_BORDER, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    lv_obj_set_style_text_font(button, &lv_font_chinese_16, 0);
    lv_obj_set_style_text_color(button, COLOR_ACCENT, 0);
    lv_obj_set_style_text_color(button, COLOR_PRIMARY_DARK, LV_STATE_PRESSED);
    lv_obj_set_style_text_color(button, COLOR_DISABLED_TEXT, LV_STATE_DISABLED);
    lv_obj_set_style_border_color(button, COLOR_BORDER, LV_STATE_DISABLED);
    lv_obj_set_style_outline_color(button, COLOR_PRIMARY, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_width(button, 2, LV_STATE_FOCUS_KEY);
    if (cb) lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, data);
    lv_obj_remove_flag(button,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *caption = lv_label_create(button); label_safe(caption, label); lv_obj_center(caption);
    lv_obj_remove_flag(caption,LV_OBJ_FLAG_CLICKABLE);
    return button;
}

static void button_filled(lv_obj_t *button, bool teal)
{
    lv_obj_set_style_bg_color(button, teal ? COLOR_ACCENT_FILL : COLOR_PRIMARY_FILL, 0);
    lv_obj_set_style_bg_color(button, teal ? COLOR_ACCENT_PRESSED : COLOR_PRIMARY_PRESSED, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(button, teal ? COLOR_ACCENT : COLOR_PRIMARY, 0);
    lv_obj_set_style_text_color(button, lv_color_white(), 0);
    lv_obj_set_style_text_color(button, lv_color_white(), LV_STATE_PRESSED);
}

static void metric_tile(lv_obj_t *parent, unsigned index, int x, int y, int w,
                        const char *title, bool teal)
{
    lv_obj_t *tile=panel(parent,x,y,w,62);
    lv_obj_set_style_radius(tile,7,0);
    lv_obj_set_style_border_width(tile,0,0);
    lv_obj_set_style_bg_color(tile,teal ? COLOR_ACCENT_SOFT : COLOR_PRIMARY_SOFT,0);
    lv_obj_t *name=text_at(tile,12,7,w-24,title,false);
    lv_obj_set_style_text_color(name,teal ? COLOR_ACCENT : COLOR_ACCENT,0);
    s_sensor_value[index]=text_at(tile,12,31,w-24,"--",true);
}

static void select_page_locked(unsigned page)
{
    if (page > 1) page = 0;
    s_current_page = page;
    lv_obj_t *pages[] = {s_safety_page, s_chat_container, s_sidebar};
    for (unsigned i = 0; i < 3; ++i) {
        if (pages[i]) {
            if (i == page) lv_obj_remove_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
        }
        if (s_nav[i]) {
            bool selected=i==page;
            lv_obj_set_style_bg_color(s_nav[i],selected ? COLOR_PRIMARY_FILL : COLOR_BG,0);
            lv_obj_set_style_bg_color(s_nav[i],selected ? COLOR_PRIMARY_PRESSED : COLOR_PRIMARY_SOFT,LV_STATE_PRESSED);
            lv_obj_set_style_border_color(s_nav[i],selected ? COLOR_PRIMARY : COLOR_BORDER,0);
            lv_obj_set_style_text_color(s_nav[i],selected ? lv_color_white() : COLOR_ACCENT,0);
            lv_obj_set_style_text_color(s_nav[i],selected ? lv_color_white() : COLOR_PRIMARY_DARK,LV_STATE_PRESSED);
            lv_obj_set_style_text_color(lv_obj_get_child(s_nav[i],0),selected ? lv_color_white() : COLOR_ACCENT,0);
        }
    }
    if (s_btn_clear) {
        if (page == 1) lv_obj_remove_flag(s_btn_clear, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_btn_clear, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_manager_select_page(unsigned page)
{
    if (page == 2) { if (s_button_cb) s_button_cb(BTN_FACE_ID); return; }
    if (!s_display || !lvgl_port_lock(100)) return;
    select_page_locked(page); lvgl_port_unlock();
}

static void on_nav(lv_event_t *e) { select_page_locked((unsigned)(uintptr_t)lv_event_get_user_data(e)); }
static void on_action(lv_event_t *e)
{
    ui_button_id_t id = (ui_button_id_t)(uintptr_t)lv_event_get_user_data(e);
    if (s_button_cb) s_button_cb(id);
    else ui_manager_show_alert(UI_ALERT_INFO, "功能尚未接入，请检查节点与配置");
}
static void on_safety_action(lv_event_t *e)
{
    bool reset = (bool)(uintptr_t)lv_event_get_user_data(e);
    if (s_safety_action_cb) s_safety_action_cb(reset);
    /* Never clear a latched state here: monitor owns acknowledge/recovery. */
}
static void on_cancel(lv_event_t *e)
{
    (void)e;
    if (s_voice_cancel_cb) s_voice_cancel_cb();
    ui_manager_cancel_voice_recording();
    ui_manager_set_voice_phase(UI_VOICE_CANCELLED, "本轮对话已取消");
}
static void on_close_detail(lv_event_t *e)
{
    (void)e;
    if (s_detail_panel) lv_obj_add_flag(s_detail_panel, LV_OBJ_FLAG_HIDDEN);
}

void ui_manager_set_safety_action_callback(ui_safety_action_cb_t cb) { s_safety_action_cb = cb; }
void ui_manager_update_safety(const ui_safety_snapshot_t *snapshot)
{
    if (!snapshot) return;
    portENTER_CRITICAL(&s_safety_mux);
    s_safety = *snapshot;
    s_safety.risk_source[sizeof(s_safety.risk_source)-1] = 0;
    s_safety.next_action[sizeof(s_safety.next_action)-1] = 0;
    s_safety.vision_summary[sizeof(s_safety.vision_summary)-1] = 0;
    s_safety_received_us = esp_timer_get_time();
    portEXIT_CRITICAL(&s_safety_mux);
}

/* LVGL invokes this under its own lock. Refresh must not depend on ui_task,
 * which also handles microphone cleanup and other potentially slow work. */
static void safety_refresh(lv_timer_t *timer)
{
    const int64_t progress_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_ui_progress_mux);
    s_last_lvgl_tick_us = progress_us;
    portEXIT_CRITICAL(&s_ui_progress_mux);

    (void)timer;
    if (!s_risk_title) return;
    ui_safety_snapshot_t state;
    int64_t received;
    portENTER_CRITICAL(&s_safety_mux);
    state = s_safety; received = s_safety_received_us;
    portEXIT_CRITICAL(&s_safety_mux);
    /* Read time after the cross-core snapshot: a new publisher must never
     * make a negative age wrap into a huge unsigned stale interval. */
    int64_t now = esp_timer_get_time();
    uint64_t elapsed = received > 0 ? (now > received ? (uint64_t)(now - received) / 1000 : 0) : UINT32_MAX;
    uint64_t sensor_age = (uint64_t)state.sensor_age_ms + elapsed;
    uint64_t vision_age = (uint64_t)state.vision_age_ms + elapsed;
    bool fresh = received > 0 && state.sensor_online && sensor_age <= (state.sensor_ttl_ms ? state.sensor_ttl_ms : 6000);
    bool all_valid = fresh && state.dht_valid && state.gas_valid && state.smoke_valid
        && isfinite(state.temperature_c) && state.temperature_c >= -40 && state.temperature_c <= 85
        && isfinite(state.humidity_pct) && state.humidity_pct >= 0 && state.humidity_pct <= 100
        && isfinite(state.smoke_raw) && state.smoke_raw >= 0
        && isfinite(state.eco2_ppm) && state.eco2_ppm >= 0
        && isfinite(state.tvoc_ppb) && state.tvoc_ppb >= 0;
    ui_safety_level_t level = state.level;
    if (state.critical_latched) level = state.recovery_ready ? UI_SAFETY_RECOVERING : UI_SAFETY_DANGER;
    else if (!all_valid && level == UI_SAFETY_NORMAL) level = fresh ? UI_SAFETY_UNKNOWN : UI_SAFETY_OFFLINE;
    const char *title = "信息不足 / 待核实";
    const char *tag = "待核实";
    lv_color_t color = COLOR_ACCENT, tint = COLOR_PRIMARY_SOFT;
    switch (level) {
        case UI_SAFETY_NORMAL: title = "当前未见异常"; tag="未见异常"; color=COLOR_SUCCESS; tint=COLOR_SUCCESS_SOFT; break;
        case UI_SAFETY_WARNING: title = "发现异常 / 需要复核"; tag="需要复核"; color=COLOR_WARNING; tint=COLOR_WARNING_SOFT; break;
        case UI_SAFETY_DANGER: title = "危险告警 / 立即处置"; tag="立即处置"; color=COLOR_DANGER; tint=COLOR_DANGER_SOFT; break;
        case UI_SAFETY_OFFLINE: title = "节点离线 / 状态未知"; tag="状态未知"; break;
        case UI_SAFETY_RECOVERING: title = "恢复观察 / 尚未复位"; tag="恢复观察"; color=COLOR_WARNING; tint=COLOR_WARNING_SOFT; break;
        default: break;
    }
    label_safe(s_risk_title, title);
    lv_obj_set_style_text_color(s_risk_title, color, 0);
    lv_obj_set_style_bg_color(s_risk_panel,tint,0);
    lv_obj_set_style_border_color(s_risk_panel,color,0);
    lv_obj_set_style_bg_color(s_risk_edge,color,0);
    label_safe(s_risk_tag,tag);
    lv_obj_set_style_text_color(s_risk_tag,color,0);
    label_safe(s_risk_source, state.risk_source[0] ? state.risk_source : "等待传感器数据");
    char line[480], temp[32]="--", humidity[32]="--", smoke[32]="--", eco2[32]="--", tvoc[32]="--";
    if (fresh && state.dht_valid && isfinite(state.temperature_c) && isfinite(state.humidity_pct)) {
        snprintf(temp,sizeof(temp),"%.1f C",state.temperature_c); snprintf(humidity,sizeof(humidity),"%.1f %%",state.humidity_pct);
    }
    if (fresh && state.smoke_valid && isfinite(state.smoke_raw)) snprintf(smoke,sizeof(smoke),"%.0f ADC",state.smoke_raw);
    if (fresh && state.gas_valid && isfinite(state.eco2_ppm) && isfinite(state.tvoc_ppb)) {
        snprintf(eco2,sizeof(eco2),"%.0f ppm",state.eco2_ppm); snprintf(tvoc,sizeof(tvoc),"%.0f ppb",state.tvoc_ppb);
    }
    const char *values[]={temp,humidity,smoke,eco2,tvoc};
    for(unsigned i=0;i<5;i++) {
        label_safe(s_sensor_value[i],values[i]);
        lv_obj_set_style_text_color(s_sensor_value[i],values[i][0]=='-' ? COLOR_MUTED : COLOR_TEXT,0);
    }
    const unsigned long frames = (unsigned long)state.sensor_sample_count;
    if (!received || !frames) snprintf(line,sizeof(line),"等待传感器数据");
    else if (!fresh) snprintf(line,sizeof(line),"已收 %lu 帧 | %llu 秒未更新",frames,(unsigned long long)(sensor_age/1000));
    else if (state.sensor_warming && state.sensor_warmup_valid)
        snprintf(line,sizeof(line),"已收 %lu 帧 | %.1f 秒前 | 预热 %u%%",frames,sensor_age/1000.0,state.sensor_warmup_pct);
    else snprintf(line,sizeof(line),"收到 %lu 帧 | %.1f 秒前 | %s",frames,sensor_age/1000.0,all_valid?"采样正常":"部分通道待核实");
    label_safe(s_sensor_age,line);
    lv_obj_set_style_text_color(s_sensor_age,fresh ? COLOR_ACCENT : COLOR_WARNING,0);
    const char *vision = "未接入";
    if (state.vision_state != UI_NODE_OFFLINE && vision_age <= (state.vision_ttl_ms ? state.vision_ttl_ms : 3000)) {
        switch(state.vision_state) {
            case UI_NODE_READY: vision="图像已复核"; break;
            case UI_NODE_WARNING: vision="有待核实事件"; break;
            case UI_NODE_ERROR: vision="待复核"; break;
            default: vision="等待分析"; break;
        }
    }
    snprintf(line,sizeof(line),"MaixCAM Pro / %s",vision); label_safe(s_vision_title,line);
    lv_obj_set_style_text_color(s_vision_title,state.vision_state==UI_NODE_WARNING && strcmp(vision,"未接入")!=0 ? COLOR_WARNING : COLOR_ACCENT,0);
    if (strcmp(vision,"未接入") == 0) label_safe(s_vision_detail,"等待视觉节点");
    else { snprintf(line,sizeof(line),"更新 %llu 秒前\n%s",(unsigned long long)(vision_age/1000),state.vision_summary[0]?state.vision_summary:"等待分析结果"); label_safe(s_vision_detail,line); }
    snprintf(line,sizeof(line),"待处置 %u 项 / %s",state.pending_events,state.acknowledged?"已确认":"等待确认"); label_safe(s_pending_title,line);
    lv_obj_set_style_text_color(s_pending_title,state.pending_events ? color : COLOR_TEXT,0);
    lv_obj_set_style_border_color(s_response_panel,state.pending_events ? color : COLOR_BORDER,0);
    label_safe(s_next_action,state.next_action[0]?state.next_action:"暂无待处理事件");
    if (state.pending_events || state.critical_latched) lv_obj_remove_state(s_ack_button,LV_STATE_DISABLED); else lv_obj_add_state(s_ack_button,LV_STATE_DISABLED);
    if (state.pending_events > 0 && state.recovery_ready && state.acknowledged) lv_obj_remove_state(s_reset_button,LV_STATE_DISABLED); else lv_obj_add_state(s_reset_button,LV_STATE_DISABLED);
    if(s_detail_mode==1 && s_detail_ack && s_detail_reset) {
        if(state.pending_events || state.critical_latched) lv_obj_remove_state(s_detail_ack,LV_STATE_DISABLED); else lv_obj_add_state(s_detail_ack,LV_STATE_DISABLED);
        if(state.pending_events && state.recovery_ready && state.acknowledged) lv_obj_remove_state(s_detail_reset,LV_STATE_DISABLED); else lv_obj_add_state(s_detail_reset,LV_STATE_DISABLED);
        snprintf(line,sizeof(line),"待处置 %u 项 / %s / %s",state.pending_events,
            state.acknowledged?"已确认":"等待确认",state.recovery_ready?"读数已恢复":"等待有效读数恢复");
        label_safe(s_detail_state,line);
    }
    if(s_actuator_feedback_label && s_detail_mode==1) {
        char feedback[sizeof(s_actuator_feedback)];
        portENTER_CRITICAL(&s_actuator_feedback_mux);
        memcpy(feedback,s_actuator_feedback,sizeof(feedback));
        portEXIT_CRITICAL(&s_actuator_feedback_mux);
        label_safe(s_actuator_feedback_label,feedback);
    }
    static bool prior_latch;
    if (state.critical_latched && !prior_latch) { select_page_locked(0); if(s_detail_panel) lv_obj_add_flag(s_detail_panel,LV_OBJ_FLAG_HIDDEN); }
    prior_latch=state.critical_latched;
}

void ui_manager_set_voice_phase(ui_voice_phase_t phase, const char *detail)
{
    static const char *names[]={"待命","正在聆听","正在识别","正在思考","正在播报","已取消","语音故障"};
    if (phase < UI_VOICE_IDLE || phase > UI_VOICE_ERROR) phase=UI_VOICE_ERROR;
    if (!s_lbl_voice || !lvgl_port_lock(100)) return;
    s_voice_phase=phase;
    s_voice_active=phase==UI_VOICE_LISTENING;
    char state[80]; snprintf(state,sizeof(state),"语音 / %s",names[phase]); label_safe(s_lbl_voice,state);
    bool active=phase>=UI_VOICE_LISTENING && phase<=UI_VOICE_SPEAKING;
    lv_color_t voice_color=phase==UI_VOICE_ERROR ? COLOR_DANGER : active ? COLOR_ACCENT : COLOR_MUTED;
    lv_obj_set_style_text_color(s_lbl_voice,voice_color,0);
    if(s_lbl_sys_voice) { label_safe(s_lbl_sys_voice,state); lv_obj_set_style_text_color(s_lbl_sys_voice,voice_color,0); }
    if(s_voice_btn_lbl) label_safe(s_voice_btn_lbl,phase==UI_VOICE_LISTENING?"结束说话":"开始说话");
    bool busy=phase==UI_VOICE_RECOGNIZING||phase==UI_VOICE_THINKING||phase==UI_VOICE_SPEAKING;
    if(s_btn_voice) { if(busy) lv_obj_add_state(s_btn_voice,LV_STATE_DISABLED); else lv_obj_remove_state(s_btn_voice,LV_STATE_DISABLED); }
    if(s_cancel_button) { if(busy||s_voice_active) lv_obj_remove_state(s_cancel_button,LV_STATE_DISABLED); else lv_obj_add_state(s_cancel_button,LV_STATE_DISABLED); }
    if(s_voice_detail) { label_safe(s_voice_detail,detail?detail:names[phase]); lv_obj_set_style_text_color(s_voice_detail,voice_color,0); }
    lvgl_port_unlock();
}

static void create_main_ui(void)
{
    lv_obj_t *scr=lv_display_get_screen_active(s_display);
    lv_obj_set_style_bg_color(scr,COLOR_BG,0); lv_obj_set_style_bg_opa(scr,LV_OPA_COVER,0);
    lv_obj_remove_flag(scr,LV_OBJ_FLAG_SCROLLABLE);
    s_status_bar=panel(scr,0,0,1024,50);
    lv_obj_set_style_bg_color(s_status_bar,COLOR_STATUS_BG,0);
    lv_obj_set_style_border_width(s_status_bar,0,0); lv_obj_set_style_radius(s_status_bar,0,0);
    s_lbl_time=text_at(s_status_bar,18,14,420,"小安 / 实验安全中心",true);
    lv_obj_set_style_text_color(s_lbl_time,COLOR_PRIMARY_DARK,0);
    s_lbl_voice=text_at(s_status_bar,490,17,150,"语音 / 待命",false);
    s_lbl_face=text_at(s_status_bar,665,17,165,"人脸摄像头未就绪",false);
    lv_obj_set_height(s_lbl_face,24); lv_label_set_long_mode(s_lbl_face,LV_LABEL_LONG_DOT);
    s_lbl_wifi=text_at(s_status_bar,846,17,165,"网络离线",false);
    s_nav[0]=button_at(scr,18,55,178,"安全总览",on_nav,(void*)0);
    s_nav[1]=button_at(scr,206,55,178,"实验指导",on_nav,(void*)1);
    s_nav[2]=button_at(scr,394,55,178,"人脸识别",on_action,(void*)BTN_FACE_ID);
    button_at(scr,856,55,150,"扫码进入后台",on_action,(void*)BTN_WEB_CONSOLE);
    s_alert_bar=panel(scr,18,102,988,24); lv_obj_set_style_border_width(s_alert_bar,0,0);
    lv_obj_set_style_bg_color(s_alert_bar,COLOR_PRIMARY_SOFT,0);
    s_lbl_alert=text_at(s_alert_bar,8,3,972,"等待传感器数据",false);
    lv_obj_set_style_text_color(s_lbl_alert,COLOR_PRIMARY_DARK,0);
    lv_obj_set_height(s_lbl_alert,20); lv_label_set_long_mode(s_lbl_alert,LV_LABEL_LONG_DOT);
    s_safety_page=panel(scr,18,134,988,386);
    lv_obj_set_style_border_width(s_safety_page,0,0); lv_obj_set_style_bg_color(s_safety_page,COLOR_BG,0);
    lv_obj_t *risk=panel(s_safety_page,0,0,604,112); s_risk_panel=risk;
    lv_obj_set_style_bg_color(risk,COLOR_PRIMARY_SOFT,0); lv_obj_set_style_border_color(risk,COLOR_PRIMARY,0);
    s_risk_edge=panel(risk,0,0,5,112);
    lv_obj_set_style_bg_color(s_risk_edge,COLOR_PRIMARY,0); lv_obj_set_style_border_width(s_risk_edge,0,0);
    lv_obj_set_style_radius(s_risk_edge,0,0);
    s_risk_title=text_at(risk,16,14,450,"信息不足 / 待核实",true);
    lv_obj_set_style_text_color(s_risk_title,COLOR_ACCENT,0);
    s_risk_tag=text_at(risk,478,13,106,"待核实",false);
    lv_obj_set_style_bg_color(s_risk_tag,COLOR_SURFACE,0); lv_obj_set_style_bg_opa(s_risk_tag,LV_OPA_COVER,0);
    lv_obj_set_style_pad_ver(s_risk_tag,5,0); lv_obj_set_style_text_align(s_risk_tag,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_set_style_radius(s_risk_tag,5,0); lv_obj_set_style_text_color(s_risk_tag,COLOR_ACCENT,0);
    s_risk_source=text_at(risk,16,49,570,"等待传感器数据",false);
    lv_obj_set_height(s_risk_source,54); lv_label_set_long_mode(s_risk_source,LV_LABEL_LONG_DOT);
    lv_obj_t *sensors=panel(s_safety_page,0,122,604,224);
    lv_obj_t *sensor_title=text_at(sensors,16,12,300,"环境监测",true);
    lv_obj_set_style_text_color(sensor_title,COLOR_PRIMARY_DARK,0);
    metric_tile(sensors,0,16,45,280,"温度",false);
    metric_tile(sensors,1,306,45,280,"湿度",true);
    metric_tile(sensors,2,16,117,183,"烟雾相对值",false);
    metric_tile(sensors,3,209,117,183,"eCO2",false);
    metric_tile(sensors,4,402,117,184,"TVOC",true);
    s_sensor_age=text_at(sensors,16,191,575,"等待传感器数据",false);
    lv_obj_set_height(s_sensor_age,24); lv_label_set_long_mode(s_sensor_age,LV_LABEL_LONG_DOT);
    lv_obj_t *vision=panel(s_safety_page,616,0,370,164);
    s_vision_title=text_at(vision,14,14,340,"MaixCAM Pro / 未接入",true);
    lv_obj_set_style_text_color(s_vision_title,COLOR_ACCENT,0);
    s_vision_detail=text_at(vision,14,48,340,"等待视觉节点",false);
    lv_obj_set_height(s_vision_detail,56); lv_label_set_long_mode(s_vision_detail,LV_LABEL_LONG_DOT);
    button_filled(button_at(vision,14,110,155,"发起复核",on_action,(void*)BTN_START_PATROL),false);
    button_at(vision,180,110,170,"查看巡检",on_action,(void*)BTN_INSPECTION);
    lv_obj_t *response=panel(s_safety_page,616,176,370,170); s_response_panel=response;
    s_pending_title=text_at(response,14,12,340,"待处置 0 项 / 等待确认",true);
    s_next_action=text_at(response,14,45,340,"暂无待处理事件",false);
    lv_obj_set_height(s_next_action,61); lv_label_set_long_mode(s_next_action,LV_LABEL_LONG_DOT);
    s_ack_button=button_at(response,14,114,155,"确认事件",on_safety_action,(void*)0);
    button_filled(s_ack_button,false);
    s_reset_button=button_at(response,180,114,170,"恢复后复位",on_safety_action,(void*)1);
    lv_obj_add_state(s_ack_button,LV_STATE_DISABLED); lv_obj_add_state(s_reset_button,LV_STATE_DISABLED);
    s_chat_container=panel(scr,18,134,988,386);
    lv_obj_add_flag(s_chat_container,LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(s_chat_container,LV_DIR_VER);
    lv_obj_set_style_pad_all(s_chat_container,12,0);
    s_chat_inner=lv_obj_create(s_chat_container);
    lv_obj_set_width(s_chat_inner,LV_PCT(100)); lv_obj_set_height(s_chat_inner,LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_chat_inner,LV_OPA_TRANSP,0); lv_obj_set_style_border_width(s_chat_inner,0,0);
    lv_obj_set_style_pad_all(s_chat_inner,0,0); lv_obj_set_style_pad_row(s_chat_inner,10,0);
    lv_obj_remove_flag(s_chat_inner,LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_flex_flow(s_chat_inner,LV_FLEX_FLOW_COLUMN);
    /* Local face video is the only on-device camera view. */
    s_bottom_bar=panel(scr,0,528,1024,72); lv_obj_set_style_border_width(s_bottom_bar,0,0);
    lv_obj_set_style_bg_color(s_bottom_bar,COLOR_BOTTOM_BG,0); lv_obj_set_style_radius(s_bottom_bar,0,0);
    button_at(s_bottom_bar,18,14,144,"处置中心",on_action,(void*)BTN_RESPONSE_CENTER);
    button_at(s_bottom_bar,172,14,130,"事件摘要",on_action,(void*)BTN_BRIEFING);
    button_at(s_bottom_bar,312,14,120,"Web后台",on_action,(void*)BTN_WEB_CONSOLE);
    s_voice_detail=text_at(s_bottom_bar,446,24,180,"语音待命",false);
    lv_obj_set_height(s_voice_detail,28); lv_label_set_long_mode(s_voice_detail,LV_LABEL_LONG_DOT);
    s_btn_voice=button_at(s_bottom_bar,644,14,168,"开始说话",on_voice_click,NULL);
    button_filled(s_btn_voice,true);
    s_voice_btn_lbl=lv_obj_get_child(s_btn_voice,0);
    s_cancel_button=button_at(s_bottom_bar,824,14,80,"取消",on_cancel,NULL);
    lv_obj_add_state(s_cancel_button,LV_STATE_DISABLED);
    s_btn_clear=button_at(s_bottom_bar,914,14,92,"清空",on_clear_btn_click,NULL);
    select_page_locked(0);
}


/* ══════════════════════════════════════════════════════════════════
 * Hardware initialization (preserved from original)
 * ══════════════════════════════════════════════════════════════════ */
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
    /* IDF 5.5.4's DMA2D failure path retains draw_sem. Use bounded CPU copy
     * so a rejected DMA submission cannot permanently stop LVGL flushing. */
    dpi_cfg.flags.use_dma2d = false;
    dpi_cfg.num_fbs = 2;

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
    lvgl_cfg.task_priority   = 4;
    lvgl_cfg.task_stack      = 8192;
    lvgl_cfg.task_affinity   = 0;
    lvgl_cfg.timer_period_ms = 5;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "lvgl port init fail");

    lvgl_port_display_cfg_t disp_cfg = {
        .io_handle     = s_dbi_io,
        .panel_handle  = s_panel,
        .buffer_size   = 1024 * 600,
        .double_buffer = false,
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

    /* ── Build main UI ── */
    if (lvgl_port_lock(0)) {
        create_main_ui();
        s_safety_timer=lv_timer_create(safety_refresh,250,NULL);
        lvgl_port_unlock();
        if (!s_safety_timer) return ESP_ERR_NO_MEM;
    }

    /* ── Backlight ON ── */
    gpio_config_t gpio_bl_cfg = {
        .pin_bit_mask = (1ULL << 26),
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&gpio_bl_cfg);
    gpio_set_level(26, 1);

    /* ── GT911 Touch (shared I2C_NUM_0 bus) ── */
    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port    = I2C_NUM_0,
        .sda_io_num  = CFG_TOUCH_I2C_SDA_GPIO,
        .scl_io_num  = CFG_TOUCH_I2C_SCL_GPIO,
        .clk_source  = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t touch_ret = i2c_new_master_bus(&i2c_cfg, &s_shared_i2c_bus);
    if (touch_ret == ESP_OK) {
        esp_lcd_touch_handle_t touch = NULL;
        esp_lcd_panel_io_handle_t tp_io_handle = NULL;
        const uint8_t gt911_addrs[] = {
            ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS,
            ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP,
        };

        vTaskDelay(pdMS_TO_TICKS(120));
        touch_ret = ESP_FAIL;
        for (int addr_idx = 0; addr_idx < 2 && touch_ret != ESP_OK; addr_idx++) {
            esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
            tp_io_config.dev_addr = gt911_addrs[addr_idx];

            touch_ret = ui_touch_io_create(s_shared_i2c_bus, tp_io_config.dev_addr, tp_io_config.scl_speed_hz, &tp_io_handle);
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
            s_touch_handle = touch;

            bool input_registered = false;
            if (lvgl_port_lock(200)) {
                lv_indev_t *indev = lv_indev_create();
                if (indev) {
                    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
                    lv_indev_set_read_cb(indev, my_touch_read_cb);
                    lv_indev_set_disp(indev, s_display);
                    lv_indev_set_long_press_time(indev, 600);
                    input_registered = true;
                }
                lvgl_port_unlock();
            }
            if (!input_registered || xTaskCreatePinnedToCoreWithCaps(touch_poll_task,
                    "touch_poll", 3072, NULL, 3, NULL, 0,
                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
                ESP_LOGE(TAG, "Touch poll init failed; UI rendering remains available");
            } else {
                ESP_LOGI(TAG, "Touch async poll ready: IO timeout=50ms, stale release=150ms");
            }

            ESP_LOGI(TAG, "GT911 touch initialized (I2C_0: SDA=%d SCL=%d INT=%d RST=%d)",
                     CFG_TOUCH_I2C_SDA_GPIO, CFG_TOUCH_I2C_SCL_GPIO,
                     CFG_TOUCH_INT_GPIO, CFG_TOUCH_RST_GPIO);
        } else {
            ESP_LOGW(TAG, "GT911 not found on I2C_0 (err=%d) - touch disabled", touch_ret);
        }
    } else {
        ESP_LOGW(TAG, "Touch I2C bus init failed (err=%d) - touch disabled", touch_ret);
        s_shared_i2c_bus = NULL;
    }

    ESP_LOGI(TAG, "XiaoAn safety-first UI ready: 1024x600, LVGL 9");
    return ESP_OK;
}

/* ══════════════════════════════════════════════════════════════════
 * Periodic tick (called from ui_task)
 * ══════════════════════════════════════════════════════════════════ */
static void face_toast_flush_locked(void);
static void face_list_flush_locked(void);

void ui_manager_tick(void)
{
    static int64_t last_stall_log_us = 0;
    const int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_ui_progress_mux);
    const int64_t last_tick_us = s_last_lvgl_tick_us;
    portEXIT_CRITICAL(&s_ui_progress_mux);
    if (last_tick_us > 0 && now_us - last_tick_us > 2000000 &&
            now_us - last_stall_log_us > 5000000) {
        portENTER_CRITICAL(&s_touch_sample_mux);
        const int64_t last_touch_us = s_touch_sample.sampled_us;
        portEXIT_CRITICAL(&s_touch_sample_mux);
        ESP_LOGW(TAG, "UI stalled: lvgl_age_ms=%lld touch_age_ms=%lld DMA_free=%u DMA_largest=%u",
            (long long)((now_us - last_tick_us)/1000),
            (long long)(last_touch_us > 0 ? (now_us - last_touch_us)/1000 : -1),
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
        last_stall_log_us = now_us;
    }

    bool toast_pending;
    bool list_pending;
    const bool face_visible = ui_manager_is_face_popup_visible();

    portENTER_CRITICAL(&s_face_toast_mux);
    toast_pending = s_face_toast_pending_dirty && face_visible;
    portEXIT_CRITICAL(&s_face_toast_mux);

    portENTER_CRITICAL(&s_face_list_mux);
    list_pending = s_face_list_dirty && face_visible;
    portEXIT_CRITICAL(&s_face_list_mux);

    if ((toast_pending || list_pending) && lvgl_port_lock(20)) {
        face_list_flush_locked();
        face_toast_flush_locked();
        lvgl_port_unlock();
    }
}

/* ══════════════════════════════════════════════════════════════════
 * I2C bus handle (shared with camera SCCB)
 * ══════════════════════════════════════════════════════════════════ */
i2c_master_bus_handle_t ui_manager_get_i2c_bus(void)
{
    return s_shared_i2c_bus;
}

/* ══════════════════════════════════════════════════════════════════
 * Status bar setters
 * ══════════════════════════════════════════════════════════════════ */
void ui_manager_set_time(const char *time_str)
{
    if (!s_lbl_time || !time_str) return;
    if (!lvgl_port_lock(200)) return;
    (void)time_str;
    lv_label_set_text(s_lbl_time, "小安 AIoT 实验智护系统");
    lvgl_port_unlock();
}

void ui_manager_set_wifi_status(bool connected, const char *ip)
{
    if (!s_lbl_wifi) return;
    if (!lvgl_port_lock(200)) return;
    if (connected && ip && ip[0]) {
        lv_label_set_text(s_lbl_wifi, ip);
        lv_obj_set_style_text_color(s_lbl_wifi, COLOR_SUCCESS, 0);
        if (s_lbl_sys_net) {
            lv_label_set_text_fmt(s_lbl_sys_net, "网络：%s", ip);
            lv_obj_set_style_text_color(s_lbl_sys_net, COLOR_SUCCESS, 0);
        }
    } else {
        lv_label_set_text(s_lbl_wifi, connected ? "正在获取地址" : "Wi-Fi 未连接");
        lv_obj_set_style_text_color(s_lbl_wifi, COLOR_MUTED, 0);
        if (s_lbl_sys_net) {
            lv_label_set_text(s_lbl_sys_net, "网络：离线");
            lv_obj_set_style_text_color(s_lbl_sys_net, COLOR_MUTED, 0);
        }
    }
    if(s_detail_mode==2 && s_detail_panel && !lv_obj_has_flag(s_detail_panel,LV_OBJ_FLAG_HIDDEN)) {
        char url[192];
        int length=connected&&ip&&ip[0] ? snprintf(url,sizeof(url),"http://%s/",ip) : -1;
        web_refresh_locked(length>0 && (size_t)length<sizeof(url) ? url : NULL,false);
    }
    lvgl_port_unlock();
}

void ui_manager_set_voice_status(const char *status)
{
    if (!status) return;
    ui_voice_phase_t phase = UI_VOICE_IDLE;
    if (strstr(status, "录音") || strstr(status, "聆听")) phase = UI_VOICE_LISTENING;
    else if (strstr(status, "识别")) phase = UI_VOICE_RECOGNIZING;
    else if (strstr(status, "思考") || strstr(status, "回复") || strstr(status, "生成")) phase = UI_VOICE_THINKING;
    else if (strstr(status, "播报") || strstr(status, "播放")) phase = UI_VOICE_SPEAKING;
    else if (strstr(status, "失败") || strstr(status, "错误")) phase = UI_VOICE_ERROR;
    else if (strstr(status, "取消")) phase = UI_VOICE_CANCELLED;
    ui_manager_set_voice_phase(phase, status);
}

void ui_manager_set_face_status(const char *name)
{
    if (!s_lbl_face) return;
    if (!lvgl_port_lock(200)) return;
    if (name && name[0]) {
        lv_label_set_text(s_lbl_face, name);
        bool unavailable=strstr(name,"未就绪") || strstr(name,"不可用") || strstr(name,"失败");
        lv_obj_set_style_text_color(s_lbl_face, unavailable ? COLOR_WARNING : COLOR_SUCCESS, 0);
    } else {
        lv_label_set_text(s_lbl_face, "人脸摄像头未就绪");
        lv_obj_set_style_text_color(s_lbl_face, COLOR_MUTED, 0);
    }
    lvgl_port_unlock();
}

/* ══════════════════════════════════════════════════════════════════
 * Chat message management
 * ══════════════════════════════════════════════════════════════════ */
static void scroll_chat_to_bottom(void)
{
    if (s_chat_container) {
        lv_obj_scroll_to_y(s_chat_container, LV_COORD_MAX, LV_ANIM_OFF);
    }
}

void ui_manager_add_user_message(const char *text)
{
    if (!text || !s_display) return;
    if (!lvgl_port_lock(200)) return;

    /* Store in message buffer */
    if (s_msg_count < MAX_CHAT_MESSAGES) {
        s_messages[s_msg_count].role = MSG_USER;
        ui_utf8_copy(s_messages[s_msg_count].text, MAX_MSG_TEXT_LEN, text);
        s_msg_count++;
    } else {
        /* Shift messages up */
        memmove(&s_messages[0], &s_messages[1], sizeof(chat_msg_t) * (MAX_CHAT_MESSAGES - 1));
        s_messages[MAX_CHAT_MESSAGES - 1].role = MSG_USER;
        ui_utf8_copy(s_messages[MAX_CHAT_MESSAGES - 1].text, MAX_MSG_TEXT_LEN, text);
    }

    /* Clear streaming reference */
    s_streaming_label = NULL;

    /* Create bubble */
    create_chat_bubble(s_chat_inner, MSG_USER, text);

    /* Scroll to bottom - must be inside lock for thread safety */
    scroll_chat_to_bottom();

    lvgl_port_unlock();
}

void ui_manager_add_assistant_message(const char *text)
{
    if (!text || !s_display) return;
    if (!lvgl_port_lock(200)) return;

    /* Store in message buffer */
    if (s_msg_count < MAX_CHAT_MESSAGES) {
        s_messages[s_msg_count].role = MSG_ASSISTANT;
        ui_utf8_copy(s_messages[s_msg_count].text, MAX_MSG_TEXT_LEN, text);
        s_msg_count++;
    } else {
        memmove(&s_messages[0], &s_messages[1], sizeof(chat_msg_t) * (MAX_CHAT_MESSAGES - 1));
        s_messages[MAX_CHAT_MESSAGES - 1].role = MSG_ASSISTANT;
        ui_utf8_copy(s_messages[MAX_CHAT_MESSAGES - 1].text, MAX_MSG_TEXT_LEN, text);
    }

    /* Create bubble */
    lv_obj_t *lbl = create_chat_bubble(s_chat_inner, MSG_ASSISTANT, text);
    s_streaming_label = lbl;

    /* Scroll to bottom - must be inside lock for thread safety */
    scroll_chat_to_bottom();

    lvgl_port_unlock();
}

void ui_manager_update_assistant_streaming(const char *text)
{
    if (!text || !s_streaming_label) return;
    if (!lvgl_port_lock(50)) return;

    lv_label_set_text(s_streaming_label, text);

    /* Also update the stored message */
    if (s_msg_count > 0) {
        int idx = s_msg_count - 1;
        if (s_messages[idx].role == MSG_ASSISTANT) {
            ui_utf8_copy(s_messages[idx].text, MAX_MSG_TEXT_LEN, text);
        }
    }

    scroll_chat_to_bottom();

    lvgl_port_unlock();
}

void ui_manager_clear_chat(void)
{
    if (!s_display) return;
    if (!lvgl_port_lock(200)) return;

    s_msg_count = 0;
    s_streaming_label = NULL;
    if (s_chat_inner) {
        lv_obj_clean(s_chat_inner);
    }

    /* Add welcome message */
    lv_obj_t *welcome = lv_label_create(s_chat_inner);
    lv_label_set_text(welcome, "你好，我是小安。今天做什么实验？");
    lv_obj_set_style_text_color(welcome, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(welcome, &lv_font_chinese_20, 0);
    lv_obj_set_width(welcome, CHAT_W - 80);
    lv_label_set_long_mode(welcome, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(welcome, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(welcome, LV_ALIGN_TOP_MID, 0, 40);

    lvgl_port_unlock();
}

/* ══════════════════════════════════════════════════════════════════
 * Alert bar
 * ══════════════════════════════════════════════════════════════════ */
void ui_manager_show_alert(ui_alert_level_t level, const char *msg)
{
    if (!s_alert_bar || !s_lbl_alert) return;
    if (!lvgl_port_lock(200)) return;

    if (level == UI_ALERT_NONE || !msg || !msg[0]) {
        lv_obj_add_flag(s_alert_bar, LV_OBJ_FLAG_HIDDEN);
        lvgl_port_unlock();
        return;
    }

    lv_color_t bg, ink;
    const char *icon;
    switch (level) {
        case UI_ALERT_ERROR:   bg=COLOR_DANGER_SOFT; ink=COLOR_DANGER; icon="[X]"; break;
        case UI_ALERT_WARNING: bg=COLOR_WARNING_SOFT; ink=COLOR_WARNING; icon="[!]"; break;
        case UI_ALERT_INFO:
        default: bg=COLOR_PRIMARY_SOFT; ink=COLOR_PRIMARY_DARK; icon="[i]"; break;
    }

    lv_obj_set_style_bg_color(s_alert_bar, bg, 0);
    lv_obj_set_style_text_color(s_lbl_alert,ink,0);
    lv_label_set_text_fmt(s_lbl_alert, "%s  %s", icon, msg);
    lv_obj_remove_flag(s_alert_bar, LV_OBJ_FLAG_HIDDEN);

    lvgl_port_unlock();
}

/* ══════════════════════════════════════════════════════════════════
 * Voice button handlers
 * ══════════════════════════════════════════════════════════════════ */
static void on_voice_press_start(lv_event_t *e)
{
    (void)e;
    /* Long-press: start recording after 500ms hold.
     * The actual start happens in on_voice_click if the press
     * duration exceeds the threshold. For simplicity, we use
     * click to toggle (tap = start/stop). */
}

static void on_voice_press_stop(lv_event_t *e)
{
    (void)e;
    /* Current UI uses click-to-toggle.  Do not stop on finger release, otherwise
     * a normal tap can start and stop recording in the same gesture. */
}

static void on_voice_click(lv_event_t *e)
{
    (void)e;
    if (s_voice_active) {
        s_voice_active = false;
        ui_manager_set_voice_phase(UI_VOICE_RECOGNIZING, NULL);
        if (s_voice_stop_cb) s_voice_stop_cb();
        return;
    }
    if (s_voice_phase == UI_VOICE_RECOGNIZING || s_voice_phase == UI_VOICE_THINKING || s_voice_phase == UI_VOICE_SPEAKING) return;
    if (s_voice_start_cb && s_voice_start_cb()) {
        s_voice_active = true;
        ui_manager_set_voice_phase(UI_VOICE_LISTENING, NULL);
    } else {
        ui_manager_show_voice_status("语音暂不可用，请稍后重试");
    }
}

static void on_face_btn_click(lv_event_t *e)
{
    (void)e;
    ui_manager_select_page(2);
}

static void on_clear_btn_click(lv_event_t *e)
{
    (void)e;
    ui_manager_clear_chat();
}

/* ══════════════════════════════════════════════════════════════════
 * Voice callback registration
 * ══════════════════════════════════════════════════════════════════ */
void ui_manager_set_voice_longpress_cb(ui_voice_start_cb_t start_cb,
                                       ui_voice_stop_cb_t stop_cb)
{
    s_voice_start_cb = start_cb;
    s_voice_stop_cb  = stop_cb;
}

void ui_manager_set_voice_cancel_cb(ui_voice_cancel_cb_t cancel_cb)
{
    s_voice_cancel_cb = cancel_cb;
}

void ui_manager_begin_wake_voice_recording(void)
{
    s_voice_active = true;
    if (s_voice_btn_lbl && lvgl_port_lock(200)) {
        lv_label_set_text(s_voice_btn_lbl, "正在聆听");
        lvgl_port_unlock();
    }
    ui_manager_set_voice_status("录音中");
}

void ui_manager_cancel_voice_recording(void)
{
    s_voice_active = false;
    if (s_voice_btn_lbl && lvgl_port_lock(200)) {
        lv_label_set_text(s_voice_btn_lbl, "点按开始对话");
        lvgl_port_unlock();
    }
    ui_manager_set_voice_status("待命");
}

void ui_manager_finish_voice_recording(void)
{
    if (!s_voice_active) return;
    s_voice_active = false;
    if (s_voice_btn_lbl && lvgl_port_lock(200)) {
        lv_label_set_text(s_voice_btn_lbl, "点按开始对话");
        lvgl_port_unlock();
    }
    ui_manager_set_voice_status("识别中");
    if (s_voice_stop_cb) s_voice_stop_cb();
}

/* ══════════════════════════════════════════════════════════════════
 * Voice status overlay
 *
 * NOTE: We never call lv_obj_del() from a non-LVGL task.
 *       Instead we create the overlay once and toggle visibility /
 *       update the label text.  This avoids the cross-thread delete
 *       crash (Load access fault in lv_event_mark_deleted).
 * ══════════════════════════════════════════════════════════════════ */
void ui_manager_show_voice_status(const char *status_text)
{
    if (!s_voice_detail || !lvgl_port_lock(50)) return;
    label_safe(s_voice_detail, status_text ? status_text : "");
    lvgl_port_unlock();
}

/* ══════════════════════════════════════════════════════════════════
 * Camera preview and image
 * ══════════════════════════════════════════════════════════════════ */
void ui_manager_update_camera_preview(const uint8_t *jpeg, size_t len)
{
    /* Legacy JPEG hook: decoding belongs to the source owner. */
    (void)jpeg;
    (void)len;
}

static void face_box_flush(void);

bool ui_manager_update_camera_image(uint32_t iw, uint32_t ih,
                                    const uint8_t *data, size_t len)
{
    /* Local P4 frames belong only to face recognition, never patrol. */
    if (!data || len == 0) return false;
    if (!s_display) return false;

    if (iw == 0 || ih == 0 || iw > 1920 || ih > 1080 || iw > SIZE_MAX / ih / 2) return false;
    size_t need = (size_t)iw * ih * 2;
    if (len < need) {
        ESP_LOGW(TAG, "Camera image too small: got %u need %u",
                 (unsigned)len, (unsigned)need);
        return false;
    }

    if (!lvgl_port_lock(30)) return false;

    bool image_shape_changed = false;
    if (!s_camera_img_buf || iw != s_camera_img_w || ih != s_camera_img_h) {
        uint8_t *new_buf = heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!new_buf) {
            ESP_LOGE(TAG, "Failed to alloc camera image buf (%u bytes)",
                     (unsigned)need);
            lvgl_port_unlock();
            return false;
        }
        uint8_t *old_buf = s_camera_img_buf;
        lv_image_cache_drop(&s_camera_img_dsc);
        s_camera_img_buf = new_buf;
        s_camera_img_w = iw;
        s_camera_img_h = ih;

        s_camera_img_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_camera_img_dsc.header.w = iw;
        s_camera_img_dsc.header.h = ih;
        s_camera_img_dsc.header.stride = iw * 2;
        s_camera_img_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_camera_img_dsc.data = s_camera_img_buf;
        s_camera_img_dsc.data_size = need;
        if(s_face_popup_img) { lv_obj_set_size(s_face_popup_img,iw,ih); lv_obj_center(s_face_popup_img); }
        if (old_buf) heap_caps_free(old_buf);

        ESP_LOGI(TAG, "Camera image buf alloc: %ux%u (%u bytes)",
                 (unsigned)iw, (unsigned)ih, (unsigned)need);
        image_shape_changed = true;
    }

    if(!image_shape_changed) lv_image_cache_drop(&s_camera_img_dsc);
    memcpy(s_camera_img_buf, data, need);

    /* Update face popup image if visible */
    if (s_face_popup_img) {
        if (!s_camera_img_active || image_shape_changed) {
            lv_image_set_src(s_face_popup_img, &s_camera_img_dsc);
        } else {
            lv_obj_invalidate(s_face_popup_img);
        }
    }
    s_camera_img_active = true;

    face_box_flush();

    lvgl_port_unlock();
    return true;
}

/* Compatibility hooks: scene imagery is intentionally absent from this LCD. */
bool ui_manager_update_patrol_image(uint32_t w,uint32_t h,const uint8_t *data,size_t len)
{ (void)w; (void)h; (void)data; (void)len; return false; }
void ui_manager_clear_patrol_image(const char *status) { (void)status; }
void ui_manager_set_patrol_status(bool connected,const char *status)
{ (void)connected; (void)status; }

const uint8_t *ui_manager_get_camera_buffer(uint32_t *w, uint32_t *h)
{
    if (w) *w = s_camera_img_w;
    if (h) *h = s_camera_img_h;
    return s_camera_img_buf;
}

/* ══════════════════════════════════════════════════════════════════
 * Face recognition popup
 * ══════════════════════════════════════════════════════════════════ */
static void face_toast_show_raw(const char *msg);
static void face_toast_show(const char *msg);
static void face_toast_flush_locked(void);
static void face_list_flush_locked(void);
static void face_list_apply_locked(const char *users, int count);

static void on_face_popup_close(lv_event_t *e)
{
    (void)e;
    if (s_face_popup_cb) s_face_popup_cb(FACE_POPUP_CLOSE, "");
    ui_manager_hide_face_popup();
}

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

/* Registration keyboard */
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

static void on_face_register_click(lv_event_t *e)
{
    (void)e;
    if (!ui_manager_is_face_popup_visible()) return;

    if (s_face_keyboard) { lv_obj_del(s_face_keyboard); s_face_keyboard = NULL; }
    if (s_face_register_modal) { lv_obj_del(s_face_register_modal); s_face_register_modal = NULL; }
    s_face_ta = NULL;

    s_face_register_modal = lv_obj_create(s_face_popup);
    lv_obj_set_pos(s_face_register_modal, 512, 50);
    lv_obj_set_size(s_face_register_modal, 480, 500);
    lv_obj_set_style_bg_color(s_face_register_modal, COLOR_STATUS_BG, 0);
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
    lv_obj_set_size(tip, 440, 26);
    lv_label_set_long_mode(tip, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(tip, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(tip, &lv_font_chinese_16, 0);
    lv_obj_align(tip, LV_ALIGN_TOP_LEFT, 0, 34);

    s_face_ta = lv_textarea_create(s_face_register_modal);
    lv_obj_set_pos(s_face_ta, 0, 62);
    lv_obj_set_size(s_face_ta, 450, 46);
    lv_textarea_set_one_line(s_face_ta, true);
    lv_textarea_set_placeholder_text(s_face_ta, "输入姓名");
    lv_obj_set_style_text_font(s_face_ta, &lv_font_chinese_16, 0);
    lv_obj_set_style_bg_color(s_face_ta,COLOR_SURFACE,0);
    lv_obj_set_style_text_color(s_face_ta,COLOR_TEXT,0);
    lv_obj_set_style_text_color(s_face_ta,COLOR_MUTED,LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_border_color(s_face_ta, COLOR_PRIMARY, 0);
    lv_obj_set_style_radius(s_face_ta, 8, 0);

    s_face_keyboard = lv_buttonmatrix_create(s_face_register_modal);
    lv_buttonmatrix_set_map(s_face_keyboard, s_face_reg_kb_map);
    lv_buttonmatrix_set_ctrl_map(s_face_keyboard, s_face_reg_kb_ctrl);
    lv_obj_set_pos(s_face_keyboard, 0, 116);
    lv_obj_set_size(s_face_keyboard, 450, 250);
    lv_obj_set_style_text_font(s_face_keyboard, &lv_font_chinese_16, 0);
    lv_obj_set_style_bg_color(s_face_keyboard,COLOR_BG,0);
    lv_obj_set_style_bg_color(s_face_keyboard,COLOR_SURFACE,LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_face_keyboard,COLOR_TEXT,LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_face_keyboard,COLOR_PRIMARY_SOFT,LV_PART_ITEMS|LV_STATE_PRESSED);
    lv_obj_set_style_text_color(s_face_keyboard,COLOR_PRIMARY_DARK,LV_PART_ITEMS|LV_STATE_PRESSED);
    lv_obj_set_style_pad_top(s_face_keyboard, 0, 0);
    lv_obj_set_style_pad_bottom(s_face_keyboard, 0, 0);
    lv_obj_set_style_pad_left(s_face_keyboard, 0, 0);
    lv_obj_set_style_pad_right(s_face_keyboard, 0, 0);
    lv_obj_set_style_pad_row(s_face_keyboard, 3, 0);
    lv_obj_set_style_pad_column(s_face_keyboard, 4, 0);
    lv_obj_add_event_cb(s_face_keyboard, on_face_reg_key_click, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *ok = lv_btn_create(s_face_register_modal);
    lv_obj_set_pos(ok, 0, 380);
    lv_obj_set_size(ok, 210, 48);
    lv_obj_set_style_bg_color(ok, COLOR_ACCENT_FILL, 0);
    lv_obj_set_style_radius(ok, 8, 0);
    lv_obj_add_event_cb(ok, on_keyboard_ok, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ok_l = lv_label_create(ok);
    lv_label_set_text(ok_l, "确认注册");
    lv_obj_set_style_text_color(ok_l, lv_color_white(), 0);
    lv_obj_set_style_text_font(ok_l, &lv_font_chinese_16, 0);
    lv_obj_center(ok_l);

    lv_obj_t *cancel = lv_btn_create(s_face_register_modal);
    lv_obj_set_pos(cancel, 230, 380);
    lv_obj_set_size(cancel, 210, 48);
    lv_obj_set_style_bg_color(cancel, COLOR_PRIMARY_SOFT, 0);
    lv_obj_set_style_radius(cancel, 8, 0);
    lv_obj_add_event_cb(cancel, on_register_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cancel_l = lv_label_create(cancel);
    lv_label_set_text(cancel_l, "取消");
    lv_obj_set_style_text_color(cancel_l, COLOR_PRIMARY_DARK, 0);
    lv_obj_set_style_text_font(cancel_l, &lv_font_chinese_16, 0);
    lv_obj_center(cancel_l);

    lv_obj_move_foreground(s_face_register_modal);
}

void ui_manager_show_face_popup(ui_face_popup_cb_t cb)
{
    if (!s_display) return;

    if (!lvgl_port_lock(200)) return;

    portENTER_CRITICAL(&s_face_popup_state_mux);
    s_face_popup_visible=false;
    ++s_face_generation;
    portENTER_CRITICAL(&s_face_toast_mux);
    s_face_toast_pending_dirty=false;
    portEXIT_CRITICAL(&s_face_toast_mux);
    portENTER_CRITICAL(&s_face_box_mux);
    s_cached_box.visible=false; s_cached_box.dirty=false;
    portEXIT_CRITICAL(&s_face_box_mux);
    portEXIT_CRITICAL(&s_face_popup_state_mux);
    /* Reuse the locked teardown so a direct reopen cannot leave registration
     * keyboard/modal pointers referring to children of the deleted popup. */
    if (s_face_popup) ui_manager_hide_face_popup();
    s_face_popup_cb = cb;

    /* Full screen overlay */
    s_face_popup = lv_obj_create(lv_display_get_screen_active(s_display));
    lv_obj_set_pos(s_face_popup, 0, 0);
    lv_obj_set_size(s_face_popup, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(s_face_popup, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_face_popup, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_face_popup, 0, 0);
    lv_obj_set_style_radius(s_face_popup, 0, 0);
    lv_obj_set_style_pad_all(s_face_popup, 0, 0);
    lv_obj_remove_flag(s_face_popup, LV_OBJ_FLAG_SCROLLABLE);

    /* Camera preview area (left side, 400px) */
    s_face_popup_camera = lv_obj_create(s_face_popup);
    lv_obj_set_pos(s_face_popup_camera, 0, 0);
    lv_obj_set_size(s_face_popup_camera, 400, SCREEN_H);
    lv_obj_set_style_bg_color(s_face_popup_camera, COLOR_CAMERA_BG, 0);
    lv_obj_set_style_bg_opa(s_face_popup_camera, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_face_popup_camera, 0, 0);
    lv_obj_set_style_radius(s_face_popup_camera, 0, 0);
    lv_obj_set_style_pad_all(s_face_popup_camera, 0, 0);
    lv_obj_remove_flag(s_face_popup_camera, LV_OBJ_FLAG_SCROLLABLE);

    s_face_popup_img = lv_image_create(s_face_popup_camera);
    lv_image_set_inner_align(s_face_popup_img, LV_IMAGE_ALIGN_CENTER);
    lv_obj_set_size(s_face_popup_img,s_camera_img_active?s_camera_img_w:400,
                    s_camera_img_active?s_camera_img_h:SCREEN_H);
    lv_obj_center(s_face_popup_img);
    lv_obj_clear_flag(s_face_popup_img, LV_OBJ_FLAG_CLICKABLE);
    if (s_camera_img_active) lv_image_set_src(s_face_popup_img, &s_camera_img_dsc);

    s_face_popup_box = lv_obj_create(s_face_popup_camera);
    lv_obj_remove_flag(s_face_popup_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_face_popup_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(s_face_popup_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_face_popup_box, 4, 0);
    lv_obj_set_style_radius(s_face_popup_box, 2, 0);
    lv_obj_add_flag(s_face_popup_box, LV_OBJ_FLAG_HIDDEN);

    /* Control panel (right side) */
    lv_obj_t *panel = lv_obj_create(s_face_popup);
    lv_obj_set_pos(panel, 400, 0);
    lv_obj_set_size(panel, SCREEN_W - 400, SCREEN_H);
    lv_obj_set_style_bg_color(panel, COLOR_STATUS_BG, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_radius(panel, 0, 0);
    lv_obj_set_style_pad_all(panel, 18, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    /* Title */
    lv_obj_t *title = lv_label_create(panel);
    lv_label_set_text(title, "人脸识别");
    lv_obj_set_style_text_color(title, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(title, &lv_font_chinese_20, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 4);

    lv_obj_t *sub = lv_label_create(panel);
    lv_label_set_text(sub, "本机摄像头");
    lv_obj_set_style_text_color(sub, COLOR_MUTED, 0);
    lv_obj_set_style_text_font(sub, &lv_font_chinese_16, 0);
    lv_obj_align(sub, LV_ALIGN_TOP_LEFT, 0, 36);

    /* Status area */
    s_face_popup_status = lv_label_create(panel);
    lv_label_set_text(s_face_popup_status, "等待验证");
    lv_obj_set_size(s_face_popup_status, SCREEN_W - 436, 60);
    lv_label_set_long_mode(s_face_popup_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(s_face_popup_status, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(s_face_popup_status, &lv_font_chinese_16, 0);
    lv_obj_set_style_bg_color(s_face_popup_status, COLOR_SURFACE, 0);
    lv_obj_set_style_bg_opa(s_face_popup_status, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_face_popup_status, 10, 0);
    lv_obj_set_style_radius(s_face_popup_status, 8, 0);
    lv_obj_align(s_face_popup_status, LV_ALIGN_TOP_LEFT, 0, 72);
    s_face_toast = s_face_popup_status;

    /* Buttons */
    const int32_t panel_w = SCREEN_W - 400 - 36;
    const char *labels[] = {"验证身份", "注册人脸", "关闭界面"};
    lv_event_cb_t cbs[] = {
        on_face_verify_click,
        on_face_register_click,
        on_face_popup_close,
    };
    lv_color_t colors[] = {COLOR_PRIMARY_FILL, COLOR_ACCENT_FILL, COLOR_SURFACE};
    const int32_t face_button_w = (panel_w - 24) / 3;

    for (int i = 0; i < 3; i++) {
        lv_obj_t *btn = lv_btn_create(panel);
        lv_obj_set_pos(btn, i * (face_button_w + 12), 150);
        lv_obj_set_size(btn, face_button_w, 56);
        lv_obj_set_style_bg_color(btn, colors[i], 0);
        lv_obj_set_style_bg_color(btn, i==0?COLOR_PRIMARY_PRESSED:i==1?COLOR_ACCENT_PRESSED:COLOR_PRIMARY_SOFT, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(btn, 8, 0);
        lv_obj_set_style_border_width(btn, i==2?1:0, 0);
        lv_obj_set_style_border_color(btn, COLOR_BORDER, 0);
        lv_obj_add_event_cb(btn, cbs[i], LV_EVENT_CLICKED, NULL);
        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, labels[i]);
        lv_obj_set_style_text_color(lbl, i==2?COLOR_ACCENT:lv_color_white(), 0);
        lv_obj_set_style_text_font(lbl, &lv_font_chinese_16, 0);
        lv_obj_center(lbl);
    }

    /* User list area */
    s_face_list_cont = lv_obj_create(panel);
    lv_obj_set_pos(s_face_list_cont, 0, 224);
    lv_obj_set_size(s_face_list_cont, panel_w, SCREEN_H - 260);
    lv_obj_set_style_bg_color(s_face_list_cont, COLOR_SURFACE, 0);
    lv_obj_set_style_bg_opa(s_face_list_cont, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_face_list_cont, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(s_face_list_cont, 1, 0);
    lv_obj_set_style_radius(s_face_list_cont, 8, 0);
    lv_obj_set_style_pad_all(s_face_list_cont, 10, 0);
    lv_obj_set_flex_flow(s_face_list_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollbar_mode(s_face_list_cont, LV_SCROLLBAR_MODE_AUTO);

    s_face_count_label = NULL;

    /* The user list is persistent data, not an old popup widget. Reapply it
     * on every opening even when no list update arrived while closed. */
    portENTER_CRITICAL(&s_face_list_mux);
    s_face_list_dirty=true;
    portEXIT_CRITICAL(&s_face_list_mux);

    portENTER_CRITICAL(&s_face_popup_state_mux);
    s_face_popup_visible = true;
    portEXIT_CRITICAL(&s_face_popup_state_mux);

    lvgl_port_unlock();
    ESP_LOGI(TAG, "Face popup shown");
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
    portENTER_CRITICAL(&s_face_toast_mux);
    s_face_toast_pending_dirty = false;
    portEXIT_CRITICAL(&s_face_toast_mux);
    face_toast_show_raw(msg);
}

static void face_toast_flush_locked(void)
{
    char msg[sizeof(s_face_toast_pending)];
    bool dirty;
    uint32_t generation=0;
    portENTER_CRITICAL(&s_face_toast_mux);
    dirty = s_face_toast_pending_dirty;
    if (dirty) {
        memcpy(msg, s_face_toast_pending, sizeof(msg));
        msg[sizeof(msg) - 1] = '\0';
        generation=s_face_toast_generation;
        s_face_toast_pending_dirty = false;
    }
    portEXIT_CRITICAL(&s_face_toast_mux);
    if (dirty && s_face_toast && generation==s_face_generation) face_toast_show_raw(msg);
}

void ui_manager_show_face_toast(const char *msg)
{
    if (!msg || !s_display) return;
    portENTER_CRITICAL(&s_face_popup_state_mux);
    bool visible=s_face_popup_visible;
    uint32_t generation=s_face_generation;
    portEXIT_CRITICAL(&s_face_popup_state_mux);
    if(!visible) return;
    bool applied = false;
    if (lvgl_port_lock(20)) {
        if (s_face_toast && generation==s_face_generation) {
            face_toast_show(msg);
            applied = true;
        }
        lvgl_port_unlock();
        if (applied) return;
    }
    portENTER_CRITICAL(&s_face_popup_state_mux);
    if (!s_face_popup_visible || generation!=s_face_generation) {
        portEXIT_CRITICAL(&s_face_popup_state_mux);
        return;
    }
    portENTER_CRITICAL(&s_face_toast_mux);
    strncpy(s_face_toast_pending, msg, sizeof(s_face_toast_pending) - 1);
    s_face_toast_pending[sizeof(s_face_toast_pending) - 1] = '\0';
    s_face_toast_pending_dirty = true;
    s_face_toast_generation=generation;
    portEXIT_CRITICAL(&s_face_toast_mux);
    portEXIT_CRITICAL(&s_face_popup_state_mux);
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
            lv_obj_set_size(row, LV_PCT(100), 38);
            lv_obj_set_style_bg_color(row, COLOR_SURFACE, 0);
            lv_obj_set_style_border_width(row, 0, 0);
            lv_obj_set_style_pad_all(row, 2, 0);
            lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t *nl = lv_label_create(row);
            lv_label_set_text(nl, token);
            lv_obj_set_style_text_color(nl, COLOR_TEXT, 0);
            lv_obj_set_style_text_font(nl, &lv_font_chinese_16, 0);
            lv_obj_set_width(nl, 400);
            lv_obj_align(nl, LV_ALIGN_LEFT_MID, 8, 0);

            lv_obj_t *db = lv_btn_create(row);
            lv_obj_set_size(db, 54, 30);
            lv_obj_align(db, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(db, COLOR_PRIMARY_SOFT, 0);
            lv_obj_set_style_radius(db, 4, 0);
            lv_obj_t *dl = lv_label_create(db);
            lv_label_set_text(dl, "删");
            lv_obj_set_style_text_color(dl, COLOR_PRIMARY_DARK, 0);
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
    if (!lvgl_port_lock(200)) return;
    if (!s_face_popup) { lvgl_port_unlock(); return; }

    portENTER_CRITICAL(&s_face_popup_state_mux);
    s_face_popup_visible = false;
    ++s_face_generation;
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
    s_face_register_modal = NULL;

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

void ui_manager_show_face_result(bool authorized, const char *name)
{
    portENTER_CRITICAL(&s_face_popup_state_mux);
    bool visible=s_face_popup_visible;
    uint32_t generation=s_face_generation;
    portEXIT_CRITICAL(&s_face_popup_state_mux);
    if(!visible) return;
    if (!lvgl_port_lock(200)) return;
    if(!s_face_popup_status || generation!=s_face_generation) { lvgl_port_unlock(); return; }

    if (authorized) {
        lv_obj_set_style_text_color(s_face_popup_status, COLOR_SUCCESS, 0);
        lv_label_set_text_fmt(s_face_popup_status, "识别成功：%s", name ? name : "");
    } else {
        lv_obj_set_style_text_color(s_face_popup_status, COLOR_DANGER, 0);
        lv_label_set_text(s_face_popup_status, "未匹配到已注册人员，请重试或注册");
    }
    lvgl_port_unlock();
}

/* ── Face box async drawing ── */
static lv_color_t face_box_color(ui_face_box_state_t state)
{
    switch (state) {
    case UI_FACE_BOX_AUTHORIZED: return COLOR_SUCCESS;
    case UI_FACE_BOX_REJECTED:   return COLOR_DANGER;
    case UI_FACE_BOX_PENDING:
    default:                     return COLOR_PRIMARY;
    }
}

void ui_manager_show_face_box(bool visible, ui_face_box_state_t state,
                              int x1, int y1, int x2, int y2,
                              uint32_t src_w, uint32_t src_h)
{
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

static void face_box_flush(void)
{
    if (!s_face_popup_box || !s_face_popup_img) return;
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
        if (s_face_popup_box) lv_obj_add_flag(s_face_popup_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    const uint32_t sw = box.src_w, sh = box.src_h;

    if (s_face_popup_img) {
        int32_t fpw = lv_obj_get_width(s_face_popup_img);
        int32_t fph = lv_obj_get_height(s_face_popup_img);
        if (fpw < 32) fpw = (int32_t)sw;
        if (fph < 32) fph = (int32_t)sh;
        float fsx = (float)fpw / (float)sw;
        float fsy = (float)fph / (float)sh;
        /* Preview pixels were resized upstream. The image itself is drawn
         * at native size; map detector coordinates to its centered position. */
        int32_t fbx = lv_obj_get_x(s_face_popup_img) + (int32_t)(box.x1 * fsx);
        int32_t fby = lv_obj_get_y(s_face_popup_img) + (int32_t)(box.y1 * fsy);
        int32_t fbw = (int32_t)((box.x2 - box.x1) * fsx);
        int32_t fbh = (int32_t)((box.y2 - box.y1) * fsy);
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

/* ══════════════════════════════════════════════════════════════════
 * Legacy compatibility stubs
 * These are no-ops for the conversational UI. They exist so that
 * main.c and other components can still call them without linker
 * errors.
 * ══════════════════════════════════════════════════════════════════ */
/* Compatibility APIs now render useful state, retaining existing signatures. */
void ui_manager_show_llm_suggestion(const char *text) { ui_manager_add_assistant_message(text); }
void ui_manager_update_voice_panel(const char *a,const char *b,const char *c,const char *d)
{ (void)b; (void)c; if(a) ui_manager_set_voice_status(a); if(d) ui_manager_show_voice_status(d); }
void ui_manager_update_dashboard(const void *data)
{ (void)data; /* opaque legacy payload has no verifiable schema; use typed update_safety. */ }
static bool s_response_door, s_response_fan, s_response_buzzer, s_response_ack;
static char s_response_last[192];
static ui_response_action_cb_t s_response_action_cb;
void ui_manager_set_door(bool open) { s_response_door=open; }
/* The close/action buttons stay fixed; only evidence text can scroll. */
static void detail_open_locked(const char *title)
{
    if(s_detail_panel) lv_obj_delete(s_detail_panel);
    s_detail_panel=s_detail_title=s_detail_body=s_detail_content=NULL;
    s_detail_ack=s_detail_reset=s_detail_state=s_detail_qrcode=NULL;
    s_actuator_feedback_label=NULL; s_detail_mode=0;
    s_detail_panel=panel(lv_display_get_screen_active(s_display),80,130,864,390);
    lv_obj_set_style_border_color(s_detail_panel,COLOR_PRIMARY,0);
    s_detail_title=text_at(s_detail_panel,20,16,670,"",true);
    lv_obj_set_style_text_color(s_detail_title,COLOR_PRIMARY_DARK,0);
    button_at(s_detail_panel,742,8,100,"返回",on_close_detail,NULL);
    label_safe(s_detail_title,title?title:"事件详情");
    lv_obj_move_foreground(s_detail_panel);
}

void ui_manager_show_app_panel(const char *title,const char *subtitle,const char *body)
{
    if(!s_display||!lvgl_port_lock(100)) return;
    detail_open_locked(title);
    s_detail_content=panel(s_detail_panel,14,64,836,312);
    lv_obj_set_style_border_width(s_detail_content,0,0);
    lv_obj_add_flag(s_detail_content,LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(s_detail_content,LV_DIR_VER);
    s_detail_body=text_at(s_detail_content,6,0,812,"",false);
    char detail[2048]; snprintf(detail,sizeof(detail),"%s%s%s",subtitle?subtitle:"",subtitle?"\n\n":"",body?body:"");
    label_safe(s_detail_body,detail);
    lvgl_port_unlock();
}

void ui_manager_set_actuator_feedback(const char *text)
{
    portENTER_CRITICAL(&s_actuator_feedback_mux);
    ui_utf8_copy(s_actuator_feedback,sizeof(s_actuator_feedback),text?text:"");
    portEXIT_CRITICAL(&s_actuator_feedback_mux);
}

void ui_manager_show_response_center(const char *body)
{
    (void)body;
    if(!s_display || !lvgl_port_lock(100)) return;
    detail_open_locked("处置中心"); s_detail_mode=1;
    s_detail_state=text_at(s_detail_panel,20,62,812,"",false);
    s_actuator_feedback_label=text_at(s_detail_panel,20,94,812,"等待操作",false);
    lv_obj_set_style_text_color(s_actuator_feedback_label,COLOR_ACCENT,0);
    const char *names[]={"风扇","门禁","蜂鸣器"};
    const char *on_labels[]={"开启","开门","开启"};
    const char *off_labels[]={"关闭","关门","关闭"};
    const ui_button_id_t on_ids[]={BTN_FAN_ON,BTN_DOOR_OPEN,BTN_BUZZER_ON};
    const ui_button_id_t off_ids[]={BTN_FAN_OFF,BTN_DOOR_CLOSE,BTN_BUZZER_OFF};
    for(unsigned i=0;i<3;i++) {
        lv_obj_t *card=panel(s_detail_panel,20+(int)i*280,138,264,142);
        text_at(card,14,16,230,names[i],true);
        button_filled(button_at(card,14,74,112,on_labels[i],on_action,(void *)(uintptr_t)on_ids[i]),i==1);
        button_at(card,136,74,112,off_labels[i],on_action,(void *)(uintptr_t)off_ids[i]);
    }
    s_detail_ack=button_at(s_detail_panel,20,326,176,"确认事件",on_safety_action,(void*)0);
    s_detail_reset=button_at(s_detail_panel,210,326,176,"恢复后复位",on_safety_action,(void*)1);
    safety_refresh(NULL);
    lvgl_port_unlock();
}

static void web_refresh_locked(const char *url, bool force)
{
    if(s_detail_mode!=2 || !s_detail_panel || !s_detail_body) return;
    bool valid=url && url[0] && strlen(url)<192 &&
        (strncmp(url,"http://",7)==0 || strncmp(url,"https://",8)==0);
    if(valid) for(const unsigned char *p=(const unsigned char *)url;*p;p++) {
        if(*p<=0x20 || *p>=0x7f) { valid=false; break; }
    }
    const char *next=valid?url:"";
    if(!force && strcmp(s_web_url,next)==0) return;
    ui_utf8_copy(s_web_url,sizeof(s_web_url),next);
    if(valid) {
#if LV_USE_QRCODE
        if(!s_detail_qrcode) {
            s_detail_qrcode=lv_qrcode_create(s_detail_panel);
            if(s_detail_qrcode) {
                lv_obj_set_pos(s_detail_qrcode,26,88); lv_qrcode_set_size(s_detail_qrcode,244);
                lv_qrcode_set_dark_color(s_detail_qrcode,lv_color_black());
                lv_qrcode_set_light_color(s_detail_qrcode,lv_color_white());
                lv_qrcode_set_quiet_zone(s_detail_qrcode,true);
            }
        }
        bool qr_ok=s_detail_qrcode && lv_qrcode_update(s_detail_qrcode,url,(uint32_t)strlen(url))==LV_RESULT_OK;
        if(s_detail_qrcode) {
            if(qr_ok) lv_obj_remove_flag(s_detail_qrcode,LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(s_detail_qrcode,LV_OBJ_FLAG_HIDDEN);
        }
#else
        bool qr_ok=false;
#endif
        lv_obj_set_pos(s_detail_body,304,98); lv_obj_set_width(s_detail_body,524);
        char detail[640]; snprintf(detail,sizeof(detail),"%s\n\n%s\n\n连接同一 Wi-Fi 后扫码",
            qr_ok?"扫描二维码进入Web后台":"二维码不可用，请在浏览器输入地址",url);
        label_safe(s_detail_body,detail);
    } else {
        if(s_detail_qrcode) lv_obj_add_flag(s_detail_qrcode,LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_detail_body,28,106); lv_obj_set_width(s_detail_body,800);
        label_safe(s_detail_body,"等待网络连接\n\n连接后自动显示二维码");
    }
}

void ui_manager_show_web_console(const char *url)
{
    if(!s_display || !lvgl_port_lock(100)) return;
    detail_open_locked("扫码进入后台"); s_detail_mode=2;
    s_detail_body=text_at(s_detail_panel,28,106,800,"",true);
    web_refresh_locked(url,true);
    lvgl_port_unlock();
}
void ui_manager_update_risk_state(float fused,float tier1,float anomaly,float vision,float conflict,const char *scene)
{
    (void)fused;(void)tier1;(void)anomaly;(void)vision;(void)conflict;
    /* Numeric risk alone must never make missing evidence look normal. */
    if(scene) { portENTER_CRITICAL(&s_safety_mux); ui_utf8_copy(s_safety.risk_source,sizeof(s_safety.risk_source),scene); portEXIT_CRITICAL(&s_safety_mux); }
}
static char s_briefing[1600];
void ui_manager_update_briefing_state(int patrols,int vision_abnormal,int sensor_alarms,int access_granted,int access_denied,
const char *e1,const char *e2,const char *e3,const char *e4,const char *e5)
{
    snprintf(s_briefing,sizeof(s_briefing),"巡检 %d / 待核实 %d / 传感告警 %d\n准入通过 %d / 拒绝 %d\n\n%s\n%s\n%s\n%s\n%s",patrols,vision_abnormal,sensor_alarms,access_granted,access_denied,e1?e1:"",e2?e2:"",e3?e3:"",e4?e4:"",e5?e5:"");
}
static struct { int patrols; float risk; int64_t time; char status[80],summary[384],evidence[256],action[192]; } s_inspection;
static portMUX_TYPE s_inspection_mux=portMUX_INITIALIZER_UNLOCKED;
void ui_manager_update_inspection_result(int patrols,int abnormal,float risk,const char *status,const char *summary,const char *evidence,const char *action)
{
    (void)abnormal;
    portENTER_CRITICAL(&s_inspection_mux);
    s_inspection.patrols=patrols;s_inspection.risk=risk;s_inspection.time=esp_timer_get_time();
    ui_utf8_copy(s_inspection.status,sizeof(s_inspection.status),status?status:"");
    ui_utf8_copy(s_inspection.summary,sizeof(s_inspection.summary),summary?summary:"");
    ui_utf8_copy(s_inspection.evidence,sizeof(s_inspection.evidence),evidence?evidence:"");
    ui_utf8_copy(s_inspection.action,sizeof(s_inspection.action),action?action:"");
    portEXIT_CRITICAL(&s_inspection_mux);
}
bool ui_manager_get_inspection_result(int *patrols,float *risk,int64_t *age_ms,char *status,size_t status_size,char *summary,size_t summary_size,char *evidence,size_t evidence_size,char *action,size_t action_size)
{
    portENTER_CRITICAL(&s_inspection_mux);
    if(!s_inspection.time) { portEXIT_CRITICAL(&s_inspection_mux); return false; }
    if(patrols) *patrols=s_inspection.patrols;
    if(risk) *risk=s_inspection.risk;
    if(age_ms)*age_ms=(esp_timer_get_time()-s_inspection.time)/1000;
    ui_utf8_copy(status,status_size,s_inspection.status);ui_utf8_copy(summary,summary_size,s_inspection.summary);
    ui_utf8_copy(evidence,evidence_size,s_inspection.evidence);ui_utf8_copy(action,action_size,s_inspection.action);
    portEXIT_CRITICAL(&s_inspection_mux); return true;
}
void ui_manager_update_response_state(bool door,bool fan,bool buzzer,bool ack,const char *last)
{s_response_door=door;s_response_fan=fan;s_response_buzzer=buzzer;s_response_ack=ack;ui_utf8_copy(s_response_last,sizeof(s_response_last),last?last:"");}
void ui_manager_set_response_action_callback(ui_response_action_cb_t cb){s_response_action_cb=cb;}
void ui_manager_show_vision_alert(const char *description){ui_manager_show_alert(UI_ALERT_WARNING,description);}
void ui_manager_show_report(const char *report){ui_manager_show_app_panel("安全日报","基于实际事件记录",report?report:s_briefing);}
void ui_manager_set_button_callback(ui_btn_cb_t cb){s_button_cb=cb;}
void ui_manager_show_access_result(bool granted,const char *info){ui_manager_show_face_result(granted,info);}
void ui_manager_show_demo_popup(void (*cb)(int choice))
{(void)cb;ui_manager_show_app_panel("演示模式","不写入真实安全状态","请通过测试工具注入带测试标识的数据。");}
static ui_cam_tune_cb_t s_cam_tune_cb;
static ui_cam_tune_save_cb_t s_cam_tune_save_cb;
void ui_manager_set_cam_tune_cb(ui_cam_tune_cb_t cb){s_cam_tune_cb=cb;}
void ui_manager_set_cam_tune_save_cb(ui_cam_tune_save_cb_t cb){s_cam_tune_save_cb=cb;}
void ui_manager_set_cam_tune_values(int r,int g,int b,int h){(void)r;(void)g;(void)b;(void)h;}
void ui_manager_show_cam_tune_popup(void)
{ui_manager_show_app_panel("摄像头设置","使用当前标定参数","此版本保留预览，参数调节请使用板端配置。");}
