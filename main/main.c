/* LabGuardian product prototype: independent local safety supervision,
 * MaixCAM Pro evidence, streamed MiMo conversation, and existing Web console.
 * No network/model result can reset a locally latched safety alarm. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_ldo_regulator.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "cJSON.h"
#include "eh_host_core.h"

#include "project_config.h"
#include "ui_manager.h"
#include "face_recognizer.h"
#include "vision_review.h"
#include "wake_reply.h"
#include "audio_manager.h"
#include "voice_session.h"
#include "guardian_monitor.h"
#include "uart_sensor.h"
#include "cam_web.h"
#include "esp_timer.h"
#include "llm_client.h"
#include "slave_ota.h"

static const char *TAG = "MAIN";

static volatile bool s_llm_ready     = false;
static volatile bool s_audio_ready   = false;
static volatile bool s_codec_ready   = false;
static volatile bool s_asr_ready     = false;
static volatile bool s_ui_ready      = false;
static volatile bool s_safety_cancel_pending = false;
static volatile bool s_face_ready;
static uint32_t s_active_turn;
static uint32_t s_record_generation;
static SemaphoreHandle_t s_voice_control_lock;
typedef struct {
    ui_button_id_t button;
    uint32_t event_sequences[4];
} manual_control_command_t;
static QueueHandle_t s_manual_control_queue;
static volatile bool s_manual_control_ready;
static char s_reply_text[1536];
static volatile bool s_wifi_ok       = false;
static volatile bool s_wifi_started  = false;
static volatile bool s_wifi_disabled = false;

static volatile bool s_voice_busy    = false;
static volatile bool s_voice_pending = false;
static portMUX_TYPE  s_voice_mux     = portMUX_INITIALIZER_UNLOCKED;


static void get_time_str(char *buf, size_t len)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (tv.tv_sec > 1000000000) {
        struct tm ti;
        localtime_r(&tv.tv_sec, &ti);
        strftime(buf, len, "%H:%M", &ti);
    } else {
        snprintf(buf, len, "boot+%llds", (long long)tv.tv_sec);
    }
}

static void voice_set_busy(bool busy)
{
    portENTER_CRITICAL(&s_voice_mux);
    s_voice_busy = busy;
    portEXIT_CRITICAL(&s_voice_mux);
}

static bool voice_try_acquire(void)
{
    bool ok = false;
    portENTER_CRITICAL(&s_voice_mux);
    if (!s_voice_busy) {
        s_voice_busy = true;
        ok = true;
    }
    portEXIT_CRITICAL(&s_voice_mux);
    return ok;
}

static bool voice_wake_guard(void)
{
    return audio_manager_is_playing() || voice_session_busy() || s_voice_busy;
}

static void finish_voice_turn(void)
{
    s_voice_pending = false;
    ui_manager_set_voice_phase(UI_VOICE_IDLE, NULL);
    ui_manager_show_voice_status(NULL);
    voice_set_busy(false);
    audio_manager_set_wake_enabled(true);
}

static void on_voice_event(const voice_session_event_t *event, void *user)
{
    (void)user;
    if (event->turn_id != s_active_turn) return;
    if (event->kind == VOICE_EVENT_TRANSCRIPT) {
        ui_manager_add_user_message(event->text);
        s_reply_text[0] = '\0';
        ui_manager_add_assistant_message("正在生成回答...");
        return;
    }
    if (event->kind == VOICE_EVENT_REPLY_DELTA) {
        strlcat(s_reply_text, event->text, sizeof(s_reply_text));
        ui_manager_update_assistant_streaming(s_reply_text);
        return;
    }
    if (event->kind == VOICE_EVENT_REPLY_FINAL) {
        strlcpy(s_reply_text, event->text, sizeof(s_reply_text));
        ui_manager_update_assistant_streaming(s_reply_text);
        return;
    }
    bool terminal = event->state == VOICE_SESSION_DONE || event->state == VOICE_SESSION_CANCELLED || event->state == VOICE_SESSION_ERROR;
    if (terminal) {
        xSemaphoreTake(s_voice_control_lock, portMAX_DELAY);
        if (event->turn_id != s_active_turn) { xSemaphoreGive(s_voice_control_lock); return; }
    }
    switch (event->state) {
    case VOICE_SESSION_ASR:
        ui_manager_set_voice_phase(UI_VOICE_RECOGNIZING, "正在识别语音"); break;
    case VOICE_SESSION_THINKING:
        ui_manager_set_voice_phase(UI_VOICE_THINKING, "正在生成回答，可点击取消"); break;
    case VOICE_SESSION_SPEAKING:
        ui_manager_set_voice_phase(UI_VOICE_SPEAKING, "正在播报，可点击打断"); break;
    case VOICE_SESSION_ERROR:
        s_voice_pending = false;
        ui_manager_show_voice_status(NULL);
        ui_manager_set_voice_phase(UI_VOICE_ERROR, "回答未完成，请重试");
        ui_manager_add_assistant_message("回答未完成，请检查网络后重试。已播内容不代表现场处置完成。");
        voice_set_busy(false); audio_manager_set_wake_enabled(true);
        break;
    case VOICE_SESSION_CANCELLED:
        s_voice_pending = false;
        ui_manager_show_voice_status(NULL);
        ui_manager_set_voice_phase(UI_VOICE_CANCELLED, "已取消，可重新提问");
        voice_set_busy(false); audio_manager_set_wake_enabled(true); break;
    case VOICE_SESSION_DONE:
        ESP_LOGI(TAG, "voice turn=%lu asr=%lums first_token=%lums first_pcm=%lums total=%lums",
            (unsigned long)event->turn_id, (unsigned long)event->metrics.asr_ms,
            (unsigned long)event->metrics.first_token_ms, (unsigned long)event->metrics.first_pcm_ms,
            (unsigned long)event->metrics.total_ms);
        finish_voice_turn(); break;
    }
    if (terminal) { s_active_turn=0; xSemaphoreGive(s_voice_control_lock); }
}

static void on_recording_complete(void)
{
    ESP_LOGI(TAG, "Recording endpoint reached");
    ui_manager_finish_voice_recording();
}

static bool wake_reply_cancelled(void *arg)
{
    uint32_t generation = (uint32_t)(uintptr_t)arg;
    xSemaphoreTake(s_voice_control_lock, portMAX_DELAY);
    bool cancelled = generation != s_record_generation || !s_voice_busy ||
                     s_safety_cancel_pending;
    xSemaphoreGive(s_voice_control_lock);
    return cancelled;
}

static void wake_record_task(void *arg)
{
    uint32_t generation = (uint32_t)(uintptr_t)arg;
    xSemaphoreTake(s_voice_control_lock, portMAX_DELAY);
    bool current = generation == s_record_generation && s_voice_busy &&
                   !s_safety_cancel_pending;
    if (current) ui_manager_set_voice_phase(UI_VOICE_SPEAKING, "我在");
    xSemaphoreGive(s_voice_control_lock);
    esp_err_t ret = current ? wake_reply_play(wake_reply_cancelled, arg) : ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_voice_control_lock, portMAX_DELAY);
    if (generation == s_record_generation && s_voice_busy) {
        if (ret == ESP_OK && !s_safety_cancel_pending) {
            ui_manager_set_voice_phase(UI_VOICE_LISTENING, "已唤醒，正在聆听");
            ui_manager_begin_wake_voice_recording();
            ret = audio_manager_start_recording();
            if (ret == ESP_OK) s_voice_pending = true;
            else finish_voice_turn();
        } else {
            finish_voice_turn();
        }
    }
    xSemaphoreGive(s_voice_control_lock);
    vTaskDelete(NULL);
}

static void on_wake_word(void)
{
    if (!s_voice_control_lock) return;
    xSemaphoreTake(s_voice_control_lock, portMAX_DELAY);
    if (!s_llm_ready || !s_audio_ready || !s_codec_ready || !s_asr_ready ||
        voice_session_busy() || !voice_try_acquire()) {
        audio_manager_set_wake_enabled(!s_voice_busy && !voice_session_busy());
        xSemaphoreGive(s_voice_control_lock);
        return;
    }
    s_active_turn=0;
    uint32_t generation = ++s_record_generation;
    audio_manager_set_wake_enabled(false);
    if (xTaskCreate(wake_record_task, "wake_record", 4096,
                    (void *)(uintptr_t)generation, 5, NULL) != pdPASS) finish_voice_turn();
    xSemaphoreGive(s_voice_control_lock);
}

static bool on_voice_start(void)
{
    if (!s_voice_control_lock) return false;
    xSemaphoreTake(s_voice_control_lock, portMAX_DELAY);
    if (!s_llm_ready || !s_audio_ready || !s_codec_ready || !s_asr_ready) {
        ui_manager_show_voice_status("语音模块未就绪");
        xSemaphoreGive(s_voice_control_lock); return false;
    }
    if (voice_session_busy() || !voice_try_acquire()) {
        ui_manager_show_voice_status("正在结束上一轮，请稍候");
        xSemaphoreGive(s_voice_control_lock); return false;
    }
    ++s_record_generation;
    s_active_turn=0;
    audio_manager_set_wake_enabled(false);
    ui_manager_set_voice_phase(UI_VOICE_LISTENING, "正在聆听");
    esp_err_t ret = audio_manager_start_recording();
    if (ret != ESP_OK) {
        finish_voice_turn();
        xSemaphoreGive(s_voice_control_lock); return false;
    }
    s_voice_pending = true;
    xSemaphoreGive(s_voice_control_lock);
    return true;
}

static void on_voice_stop(void)
{
    xSemaphoreTake(s_voice_control_lock, portMAX_DELAY);
    if (!s_voice_pending) { xSemaphoreGive(s_voice_control_lock); return; }
    uint32_t generation = s_record_generation;
    s_voice_pending = false;

    uint8_t *pcm = NULL;
    size_t pcm_len = 0;
    esp_err_t ret = audio_manager_stop_recording(&pcm, &pcm_len);
    /* Hold the control lock through conversion/submission so cancellation
     * cannot race between endpoint capture and starting a new session. */
    if (ret != ESP_OK || !pcm || pcm_len < 1600) {
        if (pcm) free(pcm);
        ui_manager_add_assistant_message("录音太短或没有有效语音。");
        finish_voice_turn();
        xSemaphoreGive(s_voice_control_lock);
        return;
    }

    if (audio_manager_last_end_reason() == AUDIO_RECORD_END_NO_SPEECH ||
        !audio_manager_recording_had_speech()) {
        free(pcm);
        ui_manager_add_assistant_message("没有检测到有效语音。");
        finish_voice_turn();
        xSemaphoreGive(s_voice_control_lock);
        return;
    }

    int16_t *stereo = (int16_t *)pcm;
    size_t mono_samples = pcm_len / 4;
    int16_t *mono = heap_caps_malloc(mono_samples * sizeof(int16_t),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mono) {
        free(pcm);
        ui_manager_add_assistant_message("内存不足，无法提交语音。");
        finish_voice_turn();
        xSemaphoreGive(s_voice_control_lock);
        return;
    }

    int slot = audio_manager_get_mic_slot();
    for (size_t i = 0; i < mono_samples; i++) {
        mono[i] = stereo[i * 2 + slot];
    }
    free(pcm);

    ui_manager_set_voice_status("识别中");
    ui_manager_show_voice_status("正在识别语音");
    guardian_core_t guard;
    guardian_monitor_get(&guard);
    sensor_data_t context = {0};
    const sensor_data_t *context_ptr = NULL;
    if (guard.quality == GUARD_VALID) {
        context.timestamp_ms = guard.sample.received_ms;
        context.payload_mask = SENSOR_PAYLOAD_ENV_ALL;
        context.temperature = guard.sample.temperature;
        context.humidity = guard.sample.humidity;
        context.co2_ppm = guard.sample.eco2_ppm;
        context.tvoc_ppb = guard.sample.tvoc_ppb;
        context.smoke_raw = guard.sample.smoke_raw;
        context.temp_alarm = guard.events[0].latched;
        context.smoke_alarm = guard.events[1].latched;
        context.gas_alarm = guard.events[2].latched || guard.events[3].latched;
        context_ptr = &context;
    }
    if (generation != s_record_generation) {
        free(mono); xSemaphoreGive(s_voice_control_lock); return;
    }
    s_reply_text[0] = '\0';
    ret = voice_session_start_pcm((uint8_t *)mono,
                                   mono_samples * sizeof(int16_t),
                                   context_ptr, &s_active_turn);
    free(mono);

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ASR start failed: %s", esp_err_to_name(ret));
        ui_manager_add_assistant_message("语音识别启动失败。");
        finish_voice_turn();
    }
    xSemaphoreGive(s_voice_control_lock);
}

static void on_voice_cancel(void)
{
    if (!s_voice_control_lock) return;
    xSemaphoreTake(s_voice_control_lock, portMAX_DELAY);
    ++s_record_generation;
    audio_manager_stop_playback(); /* includes the local wake acknowledgement */
    if (s_voice_pending || audio_manager_is_recording()) {
        s_voice_pending = false;
        audio_manager_cancel_recording();
    }
    if (voice_session_busy()) {
        voice_session_cancel();
        ui_manager_set_voice_phase(UI_VOICE_CANCELLED, "已停止播报，正在结束请求");
    } else {
        s_active_turn=0;
        finish_voice_turn();
    }
    xSemaphoreGive(s_voice_control_lock);
}

/* Manual-control callbacks only enqueue. The safety task is the sole
 * actuator-command writer, so UI clicks never wait for UART transmission. */
static bool queue_manual_control(ui_button_id_t button)
{
    manual_control_command_t command = {.button=button};
    if (button == BTN_BUZZER_OFF) {
        guardian_core_t observed;
        guardian_monitor_get(&observed);
        for (int i=0;i<4;i++) if (observed.events[i].latched)
            command.event_sequences[i] = observed.events[i].sequence;
    }
    if (!s_manual_control_ready || !s_manual_control_queue) {
        ESP_LOGW(TAG, "Control enqueue rejected: button=%u worker_ready=%d queue_ready=%d",
                 (unsigned)button, s_manual_control_ready, s_manual_control_queue != NULL);
        ui_manager_set_actuator_feedback("指令未发送，请稍后重试");
        return false;
    }
    /* Publish pending before the worker can complete the request. */
    ui_manager_set_actuator_feedback("指令已排队，等待发送");
    if (xQueueSend(s_manual_control_queue, &command, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Control enqueue full: button=%u", (unsigned)button);
        ui_manager_set_actuator_feedback("指令未发送，请稍后重试");
        return false;
    }
    ESP_LOGI(TAG, "Control enqueued: button=%u pending=%u", (unsigned)button,
             (unsigned)uxQueueMessagesWaiting(s_manual_control_queue));
    return true;
}

static void manual_control_send(const char *command, const char *sent)
{
    esp_err_t result = uart_sensor_send_cmd_checked(command);
    ESP_LOGI(TAG, "Control UART submit: %s result=%s (local TX only, no action ACK)",
             command, esp_err_to_name(result));
    ui_manager_set_actuator_feedback(result == ESP_OK ? sent : "串口发送失败，请检查S3连接");
}

/* Process at most one user action per safety tick. These commands use the
 * existing S3 protocol; no cached command value is reported as physical state. */
static bool manual_control_process(bool *manual_buzzer_on)
{
    manual_control_command_t command;
    if (!s_manual_control_queue || xQueueReceive(s_manual_control_queue, &command, 0) != pdTRUE) return false;
    ESP_LOGI(TAG, "Control dequeued: button=%u pending=%u", (unsigned)command.button,
             (unsigned)uxQueueMessagesWaiting(s_manual_control_queue));
    switch (command.button) {
    case BTN_FAN_ON: manual_control_send("CMD:FAN:100", "风扇开启指令已发送"); break;
    case BTN_FAN_OFF: manual_control_send("CMD:FAN:0", "风扇关闭指令已发送"); break;
    case BTN_DOOR_OPEN: manual_control_send("CMD:DOOR:1", "门禁开启指令已发送"); break;
    case BTN_DOOR_CLOSE: manual_control_send("CMD:DOOR:0", "门禁关闭指令已发送"); break;
    case BTN_BUZZER_ON: *manual_buzzer_on = true; return true;
    case BTN_BUZZER_OFF:
        /* Silence also acknowledges current events, never resets their latch.
         * guardian_monitor_tick runs next; a newly triggered event wins. */
        guardian_monitor_acknowledge_snapshot(command.event_sequences);
        *manual_buzzer_on = false;
        return true;
    default: break;
    }
    return false;
}

static void manual_control_sync_buzzer(int request, bool manual, int *last_request)
{
    if (request == *last_request && !manual) return;
    esp_err_t result = uart_sensor_send_cmd_checked(request ? "CMD:BUZ:1" : "CMD:BUZ:0");
    ESP_LOGI(TAG, "Control UART submit: CMD:BUZ:%d manual=%d result=%s (local TX only, no action ACK)",
             request, manual, esp_err_to_name(result));
    if (result == ESP_OK) *last_request = request;
    if (manual) ui_manager_set_actuator_feedback(result != ESP_OK ? "蜂鸣器指令未发送，请检查S3连接" :
        request ? "蜂鸣器开启指令已发送" : "蜂鸣器关闭指令已发送，告警风险保持");
}

static void on_safety_action(bool reset)
{
    ESP_LOGI(TAG, "Safety UI action: reset=%d", reset);
    if (reset) {
        if (!guardian_monitor_reset()) {
            ui_manager_show_alert(UI_ALERT_WARNING, "需先确认，且有效读数持续恢复后才能复位");
            return;
        }
        ui_manager_show_alert(UI_ALERT_INFO, "现场告警已复位，继续监测");
    } else {
        if (queue_manual_control(BTN_BUZZER_OFF))
            ui_manager_show_alert(UI_ALERT_WARNING, "确认请求已提交，告警风险保持");
    }
}

static void safety_task(void *arg)
{
    (void)arg;
    int last_buzzer_request = 0; /* do not silence an autonomous S3 alarm at boot */
    bool manual_buzzer_on = false;
    s_manual_control_ready = true;
    ESP_LOGI(TAG, "Safety control worker ready; queue_ready=%d", s_manual_control_queue != NULL);
    while (1) {
        bool manual_buzzer_command = manual_control_process(&manual_buzzer_on);
        bool new_alarm = guardian_monitor_tick();
        guardian_core_t guard;
        guardian_monitor_get(&guard);
        int buzzer_request = manual_buzzer_on ? 1 : 0;
        for (int i=0;i<4;i++) if (guard.events[i].latched && !guard.events[i].acknowledged) buzzer_request = 1;
        manual_control_sync_buzzer(buzzer_request, manual_buzzer_command, &last_buzzer_request);
        if (new_alarm) {
            /* Audio cancel is nonblocking. UI finishes microphone cleanup; the
             * safety task never waits for ASR/network/recording ownership. */
            voice_session_cancel();
            s_safety_cancel_pending = true;
        }
        if (s_ui_ready) {
            ui_safety_snapshot_t ui = {0};
            ui.level = guard.status == GUARD_DANGER ? UI_SAFETY_DANGER :
                guard.status == GUARD_WARNING ? UI_SAFETY_WARNING :
                guard.status == GUARD_NORMAL ? UI_SAFETY_NORMAL : UI_SAFETY_UNKNOWN;
            ui.sensor_online = guard.seen && guard.quality != GUARD_STALE;
            ui.sensor_age_ms = guard.seen ? (uint32_t)(esp_timer_get_time()/1000-guard.sample.received_ms) : UINT32_MAX;
            ui.sensor_ttl_ms = guard.config.stale_ms;
            ui.sensor_sample_count = guard.sample_count;
            ui.sensor_warmup_pct = guard.sample.source_warmup_pct;
            ui.sensor_warmup_valid = guard.sample.source_warmup_valid;
            ui.sensor_warming = guard.sample.source_quality_valid &&
                (guard.sample.source_quality_flags & (SENSOR_QUALITY_MQ_WARMUP | SENSOR_QUALITY_SGP_WARMUP));
            bool valid = ui.sensor_online && guard.sample.quality_ok;
            ui.dht_valid = valid && (guard.sample.mask & (GUARD_TEMP|GUARD_HUM)) == (GUARD_TEMP|GUARD_HUM);
            ui.gas_valid = valid && (guard.sample.mask & (GUARD_ECO2|GUARD_TVOC)) == (GUARD_ECO2|GUARD_TVOC);
            ui.smoke_valid = valid && (guard.sample.mask & GUARD_SMOKE);
            ui.temperature_c = guard.sample.temperature; ui.humidity_pct = guard.sample.humidity;
            ui.smoke_raw = guard.sample.smoke_raw; ui.eco2_ppm = guard.sample.eco2_ppm; ui.tvoc_ppb = guard.sample.tvoc_ppb;
            ui.critical_latched = guard.status == GUARD_DANGER;
            ui.pending_events = guard.pending;
            ui.acknowledged = true; ui.recovery_ready = guard.quality == GUARD_VALID;
            for (int i=0;i<4;i++) if (guard.events[i].latched) {
                if (!guard.events[i].acknowledged) ui.acknowledged = false;
                if (!guard.events[i].recovered) ui.recovery_ready = false;
            }
            ui.thresholds_calibrated = false;
            strlcpy(ui.risk_source, guard.events[0].latched ? "温度超过阈值" :
                guard.events[1].latched ? "烟雾原始读数超过阈值" :
                guard.events[2].latched ? "等效CO2读数偏高" : guard.events[3].latched ? "TVOC读数偏高" :
                guard.quality == GUARD_VALID ? "环境阈值监测中" : "传感器数据不完整",sizeof(ui.risk_source));
            strlcpy(ui.next_action, guard.pending ? (ui.recovery_ready ? "读数已恢复，等待复位" :
                "请停止操作并检查现场") : guard.quality==GUARD_VALID ?
                "暂无待处理事件" : "等待传感器就绪",sizeof(ui.next_action));
            vision_review_snapshot_t review={0};vision_review_get(&review);
            ui.vision_state = !review.connected ? UI_NODE_OFFLINE : review.busy || review.waiting_frame ? UI_NODE_UNKNOWN :
                !review.valid ? UI_NODE_ERROR : review.result.outcome==REVIEW_ATTENTION ? UI_NODE_WARNING :
                review.result.outcome==REVIEW_NO_OBVIOUS_RISK ? UI_NODE_READY : UI_NODE_UNKNOWN;
            ui.vision_age_ms=review.age_ms;
            ui.vision_ttl_ms=review.valid?VISION_REVIEW_TTL_MS:4000;
            strlcpy(ui.vision_summary,review.busy?"视觉分析中":
                review.waiting_frame?"等待平台视觉结果":review.valid?review.result.summary:
                !strcmp(review.status,"expired")?"分析已过期，等待新图片复核":
                !strcmp(review.status,"waiting_platform")?"等待平台视觉结果":"等待视觉分析",sizeof(ui.vision_summary));
            if (review.valid && review.result.outcome==REVIEW_ATTENTION && ui.level == UI_SAFETY_NORMAL) ui.level = UI_SAFETY_WARNING;
            ui_manager_update_safety(&ui);
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

static void on_face_result(face_result_type_t type, const char *name,
                           float confidence, int count, const char *users)
{
    (void)confidence;
    if (users) ui_manager_update_face_list(users, count);
    switch (type) {
    case FACE_AUTHORIZED:
        ui_manager_show_face_result(true, name); ui_manager_set_face_status(name); break;
    case FACE_UNKNOWN:
        ui_manager_show_face_result(false, "未识别人员"); break;
    case FACE_NO_FACE:
        ui_manager_show_face_toast("未检测到人脸，请面向本机摄像头"); break;
    case FACE_REGISTERED:
        ui_manager_show_face_toast("人脸已注册"); break;
    case FACE_DELETED:
        ui_manager_show_face_toast("人脸已删除"); break;
    case FACE_DELETE_FAIL:
        ui_manager_show_face_toast("删除失败，请刷新人员列表"); break;
    case FACE_NO_DATABASE:
        ui_manager_show_face_toast("暂无注册人脸，请先注册"); break;
    case FACE_STORAGE_UNAVAILABLE:
        ui_manager_show_face_toast("人脸存储不可用");
        ui_manager_set_face_status("人脸存储不可用");
        ESP_LOGW(TAG, "Face storage unavailable: %s", esp_err_to_name(face_recognizer_storage_error()));
        break;
    default: break;
    }
    /* Recognition is local identity evidence, never teacher login or access control. */
}

static void on_face_popup(ui_face_popup_choice_t choice, const char *name)
{
    if (choice == FACE_POPUP_CLOSE) { face_recognizer_cancel_pending(); return; }
    if (!s_face_ready) { ui_manager_show_face_toast("本机人脸模块尚未就绪"); return; }
    if (!face_recognizer_storage_ready()) { ui_manager_show_face_toast("人脸存储不可用"); return; }
    esp_err_t ret = ESP_OK;
    if (choice == FACE_POPUP_VERIFY) ret = face_recognizer_verify();
    else if (choice == FACE_POPUP_REGISTER) ret = face_recognizer_register(name);
    else if (choice == FACE_POPUP_DELETE) ret = face_recognizer_delete(name);
    if (ret != ESP_OK && !face_recognizer_storage_ready())
        ui_manager_show_face_toast("人脸存储不可用");
    else if (ret != ESP_OK && ret != ESP_ERR_NOT_FOUND)
        ui_manager_show_face_toast("操作未完成，请稍后重试");
}

static void on_btn_press(ui_button_id_t btn_id)
{
    ESP_LOGI(TAG, "UI button: id=%u", (unsigned)btn_id);
    switch (btn_id) {
    case BTN_FAN_ON: case BTN_FAN_OFF:
    case BTN_DOOR_OPEN: case BTN_DOOR_CLOSE:
    case BTN_BUZZER_ON: case BTN_BUZZER_OFF:
        (void)queue_manual_control(btn_id); break;
    case BTN_FACE_ID:
        ui_manager_show_face_popup(on_face_popup);
        if (s_face_ready) (void)face_recognizer_list();
        else ui_manager_show_face_toast("本机人脸模块启动中或未就绪");
        break;
    case BTN_VOICE_QUERY:
        ui_manager_select_page(1); (void)on_voice_start(); break;
    case BTN_START_PATROL: {
        uint32_t id=(uint32_t)(esp_timer_get_time()/1000); if(!id) id=1;
        esp_err_t err=vision_review_request(id);
        ui_manager_show_alert(err==ESP_OK?UI_ALERT_INFO:UI_ALERT_WARNING,
            err==ESP_OK?"平台按周期分析图像":"请在平台查看视觉结果；MaixCAM独立联网采图");
        break;
    }
    case BTN_INSPECTION: {
        vision_review_snapshot_t v={0};vision_review_get(&v);
        char detail[896];
        const char *status=v.busy?"视觉AI分析中":v.waiting_frame?"等待平台视觉结果":v.valid?"图片复核已完成":
            !strcmp(v.status,"capture_timeout")?"平台结果超时":!strcmp(v.status,"request_failed")?"视觉AI请求失败":
            !strcmp(v.status,"invalid_result")?"分析结果格式无效":!strcmp(v.status,"expired")?"分析结果已过期":"等待平台视觉结果";
        snprintf(detail,sizeof(detail),"视觉节点：%s\n分析状态：%s\n\n%s\n%s",
            v.connected?"已接入":"未接入",status,v.valid?v.result.summary:"暂时没有有效分析结论",v.valid?v.result.action:"");
        ui_manager_show_app_panel("视觉巡检",NULL,detail); break;
    }
    case BTN_RESPONSE_CENTER:
    case BTN_RISK_MIND:
        ui_manager_show_response_center(NULL);
        break;
    case BTN_BRIEFING:
    case BTN_GENERATE_REPORT: {
        guardian_core_t guard;
        guardian_monitor_get(&guard);
        char detail[640];
        snprintf(detail,sizeof(detail),"待处置事件：%d\n传感器状态：%s",guard.pending,
            guard.quality==GUARD_VALID?"有效":guard.quality==GUARD_STALE?"已过期":"证据不足");
        ui_manager_show_app_panel("事件摘要",NULL,detail); break;
    }
    case BTN_WEB_CONSOLE: {
        esp_netif_t *sta=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_ip_info_t ip={0}; char url[64];
        if(s_wifi_ok && sta && esp_netif_get_ip_info(sta,&ip)==ESP_OK && ip.ip.addr) {
            snprintf(url,sizeof(url),"http://" IPSTR "/",IP2STR(&ip.ip));
            ui_manager_show_web_console(url);
        } else ui_manager_show_web_console(NULL);
        break;
    }
    default: break;
    }
}

static void ui_task(void *pv)
{
    (void)pv;
    vTaskDelay(pdMS_TO_TICKS(200));

    esp_err_t ret = ui_manager_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UI init failed: %s", esp_err_to_name(ret));
        vTaskDelete(NULL);
        return;
    }

    esp_err_t codec_ret = audio_manager_init_codec(ui_manager_get_i2c_bus());
    s_codec_ready = (codec_ret == ESP_OK);
    if (!s_codec_ready) {
        ESP_LOGE(TAG, "ES8311 codec init failed: %s", esp_err_to_name(codec_ret));
        ui_manager_show_alert(UI_ALERT_ERROR, "ES8311音频未就绪");
    }

    s_ui_ready = true;
    ui_manager_set_safety_action_callback(on_safety_action);
    ui_manager_set_button_callback(on_btn_press);
    ui_manager_set_voice_longpress_cb(on_voice_start, on_voice_stop);
    ui_manager_set_voice_cancel_cb(on_voice_cancel);
    ui_manager_set_voice_status("待命");
    ui_manager_set_face_status("人脸模块启动中");

    while (1) {
        if (s_safety_cancel_pending) {
            on_voice_cancel();
            s_safety_cancel_pending=false;
        }
        ui_manager_tick();

        static int tick = 0;
        if (++tick >= 10) {
            tick = 0;
            char ts[16];
            get_time_str(ts, sizeof(ts));
            ui_manager_set_time(ts);
            /* Screen preview is exclusively the local face camera. */
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void camera_task(void *pv)
{
    (void)pv;
    while (!s_ui_ready) vTaskDelay(pdMS_TO_TICKS(100));
    face_recognizer_set_callback(on_face_result);
    esp_err_t ret=face_recognizer_init();
    if(ret==ESP_OK) ret=face_recognizer_start_runtime();
    s_face_ready=(ret==ESP_OK);
    ui_manager_set_face_status(!s_face_ready?"人脸模块未就绪":face_recognizer_storage_ready()?"人脸识别就绪":"人脸存储不可用");
    if(!s_face_ready) ESP_LOGE(TAG,"Local face pipeline: %s",esp_err_to_name(ret));
    /* The local camera belongs exclusively to ESP-WHO. Maix owns scene images. */
    vTaskDeleteWithCaps(NULL);
}

static void wifi_start(void)
{
    static bool s_wifi_init_attempted = false;
    static esp_netif_t *s_wifi_sta_netif = NULL;

    if (s_wifi_disabled) {
        return;
    }
    if (s_wifi_init_attempted && !s_wifi_started) {
        ESP_LOGW(TAG, "WiFi: previous init failed; skip re-init to keep camera stable");
        return;
    }
    s_wifi_init_attempted = true;

    ESP_LOGI(TAG, "WiFi: connecting to %s", CFG_WIFI_SSID);

    int hosted_ready = eh_host_wait_auto_init_ready(8000);
    if (hosted_ready != 0) {
        ESP_LOGW(TAG, "WiFi: ESP-Hosted/C6 not ready after wait; camera/voice UI continue offline");
        ui_manager_set_wifi_status(false, NULL);
        s_wifi_init_attempted = false;
        return;
    }
    ESP_LOGI(TAG, "WiFi: ESP-Hosted/C6 ready");

    /* ── C6 slave OTA: check slave_fw partition, OTA if needed ── */
    {
        esp_err_t ota_ret = slave_ota_perform();
        if (ota_ret == ESP_OK) {
            /* C6 was updated and reset — wait for it to re-init */
            ESP_LOGI(TAG, "WiFi: C6 OTA applied, waiting for C6 to re-init...");
            vTaskDelay(pdMS_TO_TICKS(3000));
            int re = eh_host_wait_auto_init_ready(10000);
            if (re != 0) {
                ESP_LOGW(TAG, "WiFi: C6 not ready after OTA reset; offline");
                ui_manager_set_wifi_status(false, NULL);
                return;
            }
            ESP_LOGI(TAG, "WiFi: C6 re-init OK after OTA");
        } else if (ota_ret == ESP_ERR_NOT_FOUND) {
            ESP_LOGI(TAG, "WiFi: slave_fw partition empty, OTA skipped");
        } else if (ota_ret == ESP_ERR_INVALID_STATE) {
            ESP_LOGI(TAG, "WiFi: C6 firmware already up-to-date");
        } else {
            ESP_LOGW(TAG, "WiFi: slave OTA failed: %s", esp_err_to_name(ota_ret));
        }
    }

    esp_err_t ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "WiFi: esp_netif_init failed: %s", esp_err_to_name(ret));
        ui_manager_set_wifi_status(false, NULL);
        return;
    }

    esp_netif_t *sta = s_wifi_sta_netif;
    if (!sta) {
        sta = esp_netif_create_default_wifi_sta();
        if (!sta) {
            ESP_LOGW(TAG, "WiFi: create_default_wifi_sta failed");
            ui_manager_set_wifi_status(false, NULL);
            s_wifi_disabled = true;
            return;
        }
        s_wifi_sta_netif = sta;
    }

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ret = esp_wifi_init(&wifi_cfg);
    ESP_LOGI(TAG, "WiFi: esp_wifi_init returned: %s (%d)", esp_err_to_name(ret), ret);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE && ret != ESP_ERR_INVALID_ARG) {
        ESP_LOGW(TAG, "WiFi: esp_wifi_init failed: %s; camera/voice UI continue offline",
                 esp_err_to_name(ret));
        ui_manager_set_wifi_status(false, NULL);
        s_wifi_disabled = true;
        return;
    }

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = CFG_WIFI_SSID,
            .password = CFG_WIFI_PASSWORD,
        },
    };
    ret = esp_wifi_set_mode(WIFI_MODE_STA);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "WiFi: set_mode failed: %s", esp_err_to_name(ret));
        ui_manager_set_wifi_status(false, NULL);
        s_wifi_disabled = true;
        return;
    }
    ret = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "WiFi: set_config failed: %s", esp_err_to_name(ret));
        ui_manager_set_wifi_status(false, NULL);
        s_wifi_disabled = true;
        return;
    }
    (void)esp_wifi_set_ps(WIFI_PS_NONE);
    /* Prevent AP from deauthenticating due to inactivity */
    esp_wifi_set_inactive_time(WIFI_IF_STA, 300);  /* 5 minutes */
    ret = esp_wifi_start();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "WiFi: start failed: %s", esp_err_to_name(ret));
        ui_manager_set_wifi_status(false, NULL);
        s_wifi_disabled = true;
        return;
    }
    s_wifi_started = true;
    ret = esp_wifi_connect();
    if (ret != ESP_OK && ret != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "WiFi: connect failed: %s", esp_err_to_name(ret));
    }

    s_wifi_ok = false;
    for (int i = 0; i < 30; i++) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            s_wifi_ok = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    if (s_wifi_ok) {
        /* Wait up to 5 s for DHCP to assign a real IP (not 0.0.0.0) */
        esp_netif_ip_info_t ip_info = {0};
        for (int i = 0; i < 10 && sta; i++) {
            if (esp_netif_get_ip_info(sta, &ip_info) == ESP_OK &&
                ip_info.ip.addr != 0) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(500));
        }
        if (ip_info.ip.addr != 0) {
            char ip[16];
            snprintf(ip, sizeof(ip), IPSTR, IP2STR(&ip_info.ip));
            ui_manager_set_wifi_status(true, ip);
            ESP_LOGI(TAG, "WiFi connected: %s", ip);
        } else {
            ui_manager_set_wifi_status(true, NULL);
            ESP_LOGI(TAG, "WiFi connected (IP pending)");
        }

        setenv("TZ", "CST-8", 1);
        tzset();
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "ntp.aliyun.com");
        esp_sntp_init();
    } else {
        ui_manager_set_wifi_status(false, NULL);
        ESP_LOGW(TAG, "WiFi timeout; voice cloud API requires network");
    }
}


/* HTTP invokes this only after shared-key, size, schema and age validation. */
static esp_err_t on_platform_notice(const char *json)
{
    vision_review_result_t result;
    if (!vision_review_parse(json, &result)) return ESP_ERR_INVALID_ARG;
    if (result.outcome == REVIEW_ATTENTION) {
        if (!s_voice_control_lock || xSemaphoreTake(s_voice_control_lock, 0) != pdTRUE)
            return ESP_ERR_INVALID_STATE;
        guardian_core_t guard = {0};
        guardian_monitor_get(&guard);
        if (guard.pending || !s_audio_ready || !s_asr_ready || s_safety_cancel_pending ||
            audio_manager_is_recording() || !voice_try_acquire()) {
            xSemaphoreGive(s_voice_control_lock); return ESP_ERR_INVALID_STATE;
        }
        char message[241];
        snprintf(message, sizeof(message), "视觉提示：%s。请现场核查，设备操作需人工确认。", result.summary);
        s_reply_text[0] = 0;
        ui_manager_add_assistant_message("视觉风险提示");
        esp_err_t err = voice_session_announce(message, &s_active_turn);
        if (err != ESP_OK) finish_voice_turn();
        xSemaphoreGive(s_voice_control_lock);
        if (err != ESP_OK) return err;
    }
    return vision_review_accept_platform(json);
}

void app_main(void)
{
    ESP_LOGI(TAG, "LabGuardian P4 safety supervision prototype");

    esp_ldo_channel_handle_t ldo3 = NULL;
    esp_ldo_channel_config_t ldo3_cfg = { .chan_id = 3, .voltage_mv = 2500 };
    (void)esp_ldo_acquire_channel(&ldo3_cfg, &ldo3);

    esp_ldo_channel_handle_t ldo4 = NULL;
    esp_ldo_channel_config_t ldo4_cfg = { .chan_id = 4, .voltage_mv = 2700 };
    (void)esp_ldo_acquire_channel(&ldo4_cfg, &ldo4);

    esp_err_t nvs_ret = nvs_flash_init();
    if (nvs_ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        nvs_ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_init());
    s_voice_control_lock = xSemaphoreCreateMutex();
    if (!s_voice_control_lock) { ESP_LOGE(TAG, "voice control mutex unavailable"); return; }
    ESP_ERROR_CHECK(guardian_monitor_init());
    s_manual_control_queue = xQueueCreate(4, sizeof(manual_control_command_t));
    if (!s_manual_control_queue) ESP_LOGE(TAG, "Manual actuator command queue unavailable");
    esp_err_t sensor_ret = uart_sensor_init(guardian_monitor_ingest);
    ESP_LOGI(TAG, "S3 UART safety input: %s", esp_err_to_name(sensor_ret));
    cam_web_set_product_json_cb(guardian_monitor_json);

    esp_err_t llm_ret = llm_client_init();
    s_llm_ready = (llm_ret == ESP_OK);

    esp_err_t audio_ret = audio_manager_init();
    s_audio_ready = (audio_ret == ESP_OK);
    if (s_audio_ready) {
        audio_manager_set_recording_complete_cb(on_recording_complete);
        audio_manager_set_wake_word_cb(on_wake_word);
        audio_manager_set_wake_guard_cb(voice_wake_guard);
    }

    esp_err_t asr_ret = voice_session_init(on_voice_event, NULL);
    s_asr_ready = (asr_ret == ESP_OK);

    ESP_ERROR_CHECK(vision_review_init());
    cam_web_set_vision_notice_cb(on_platform_notice);
    ESP_LOGI(TAG, "Scene vision: platform notices only; no MaixCAM-P4 USB link");


    ESP_LOGI(TAG, "Modules: LLM=%s audio=%s wake=%s voice_session=%s",
             esp_err_to_name(llm_ret), esp_err_to_name(audio_ret),
             audio_manager_wake_word_ready() ? "你好小安" : "off",
             esp_err_to_name(asr_ret));

    if (xTaskCreate(safety_task, "safety_monitor", 6144, NULL, 6, NULL) != pdPASS) {
        s_manual_control_ready = false;
        ESP_LOGE(TAG, "Safety control worker creation failed; manual controls unavailable");
    }
    xTaskCreatePinnedToCore(ui_task, "ui_task", 8192, NULL, 4, NULL, 0);
    vTaskDelay(pdMS_TO_TICKS(1200));

    if(xTaskCreatePinnedToCoreWithCaps(camera_task,"face_init",16384,NULL,3,NULL,1,
        MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)!=pdPASS)
        ESP_LOGE(TAG,"Could not create local face initialization task");
    vTaskDelay(pdMS_TO_TICKS(300));

    wifi_start();
    ESP_LOGI(TAG, "Web console: %s", esp_err_to_name(cam_web_start()));

    ESP_LOGI(TAG, "Ready: say '你好小安' or tap the voice button.");

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        if (s_wifi_disabled) {
            continue;
        }

        if (!s_wifi_started) {
            vTaskDelay(pdMS_TO_TICKS(10000));
            wifi_start();
            continue;
        }

        if (esp_wifi_sta_get_ap_info(&(wifi_ap_record_t){0}) != ESP_OK) {
            if (s_wifi_ok) {
                s_wifi_ok = false;
                ui_manager_set_wifi_status(false, NULL);
                ESP_LOGW(TAG, "WiFi lost, reconnecting");
            }
            (void)esp_wifi_connect();
        } else {
            /* DHCP can finish after association, and the address may change
             * on reconnect. Always publish a real IPv4 address for the QR. */
            esp_netif_t *sta=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            esp_netif_ip_info_t info={0};
            bool has_ip=sta && esp_netif_get_ip_info(sta,&info)==ESP_OK && info.ip.addr;
            if(has_ip) {
                char ip[16]; snprintf(ip,sizeof(ip),IPSTR,IP2STR(&info.ip));
                if(!s_wifi_ok) ESP_LOGI(TAG,"WiFi reconnected: %s",ip);
                s_wifi_ok=true;
                ui_manager_set_wifi_status(true,ip);
            } else {
                s_wifi_ok=false;
                ui_manager_set_wifi_status(true,NULL);
            }
        }
    }
}
