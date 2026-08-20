/* ================================================================
 * audio_manager.c — I2S 麦克风录音（esp_codec_dev ES8311 驱动）
 * ----------------------------------------------------------------
 * 使用 espressif/esp_codec_dev 高级 API 初始化 ES8311
 * I2S0 全双工（TX+RX），16bit/16kHz/stereo。停止录音后由上层
 * 提取麦克风有效声道，形成百度 ASR 和后续 ESP-SR 共用的 16k 单声道 PCM。
 * 录音数据写入 PSRAM 缓冲，最长 20 秒（约 1.28 MB stereo）。
 * ================================================================ */

#include "audio_manager.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "project_config.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "esp_vad.h"
#include "model_path.h"

static const char *TAG = "AudioMgr";

#define REC_SAMPLE_RATE          16000
#define REC_BIT_WIDTH            16
#define REC_CHANNELS             2
#define REC_MAX_SECONDS          20
#define REC_BUF_SIZE             (REC_SAMPLE_RATE * (REC_BIT_WIDTH / 8) * REC_CHANNELS * REC_MAX_SECONDS)

/* Endpoint detection uses ESP-SR VAD on the same microphone slot that will be
 * submitted to ASR.  RMS remains only as a safe fallback if the VAD instance
 * cannot be created.  A 2.5 s final-silence window leaves room for natural
 * thinking pauses and multi-step requests without making the user tap Stop. */
#define REC_VAD_START_RMS         90
#define REC_VAD_KEEP_RMS          60
#define REC_VAD_START_FRAMES       3
#define REC_MIN_SUBMIT_US        900000LL
/* With the ESP-SR VAD already guarding against intra-word gaps, 1.8 s is a
 * responsive natural endpoint for short laboratory turns without forcing the
 * user to tap the screen after every sentence. */
#define REC_SILENCE_AFTER_US     1800000LL
#define REC_NO_SPEECH_TIMEOUT_US 7000000LL
#define REC_VAD_FRAME_MS              30
#define REC_VAD_FRAME_SAMPLES       480

#define MCLK_MULTIPLE            I2S_MCLK_MULTIPLE_384

static i2s_chan_handle_t        s_tx_chan = NULL;
static i2s_chan_handle_t        s_rx_chan = NULL;
static esp_codec_dev_handle_t   s_codec = NULL;

static uint8_t  *s_rec_buf = NULL;
static volatile size_t   s_rec_len = 0;
static volatile bool     s_recording = false;
static volatile bool     s_capture_writing = false;
static int64_t           s_record_started_us = 0;
static bool              s_vad_speech_seen = false;
static int64_t           s_vad_last_voice_us = 0;
static unsigned          s_vad_start_run = 0;
static volatile int      s_record_mic_slot = 0;
static volatile audio_record_end_reason_t s_last_end_reason = AUDIO_RECORD_END_MANUAL;
static TaskHandle_t      s_capture_task = NULL;
static TaskHandle_t      s_complete_task = NULL;
static audio_recording_complete_cb_t s_recording_complete_cb = NULL;
static audio_wake_word_cb_t s_wake_word_cb = NULL;
static audio_wake_guard_cb_t s_wake_guard_cb = NULL;
static portMUX_TYPE s_audio_state_mux = portMUX_INITIALIZER_UNLOCKED;

static srmodel_list_t   *s_sr_models = NULL;
static const esp_wn_iface_t *s_wakenet = NULL;
static model_iface_data_t *s_wakenet_data = NULL;
static int               s_wakenet_frame_samples = 512;
static volatile bool     s_wake_ready = false;
static volatile bool     s_wake_enabled = true;
static volatile bool     s_codec_ready = false;
static volatile int      s_preferred_mic_slot = 0;
static int16_t          *s_capture_stereo = NULL;
static int16_t          *s_wake_mono = NULL;
static size_t            s_capture_bytes = 0;
static vad_handle_t      s_endpoint_vad = NULL;

static int audio_frame_rms_slot_dc(const int16_t *stereo, int samples, int slot)
{
    if (!stereo || samples <= 0) return 0;
    int64_t sum = 0;
    int64_t energy = 0;
    slot = slot ? 1 : 0;
    for (int i = 0; i < samples; i++) {
        int32_t sample = stereo[i * 2 + slot];
        sum += sample;
        energy += (int64_t)sample * sample;
    }
    double mean = (double)sum / samples;
    double variance = (double)energy / samples - mean * mean;
    if (variance < 0.0) variance = 0.0;
    return (int)sqrt(variance);
}

/* ══════════════════════════════════════════════════════════════════
 * I2S 全双工初始化（TX+RX，MCLK=384×fs）
 * ══════════════════════════════════════════════════════════════════ */
static esp_err_t i2s_init(void)
{
    /* TX channel（DAC 播放，即使不用也必须创建） */
    i2s_chan_config_t tx_chan_cfg = {
        .id            = I2S_NUM_0,
        .role          = I2S_ROLE_MASTER,
        .dma_desc_num  = 4,
        .dma_frame_num = 256,
        .auto_clear    = true,
    };
    esp_err_t ret = i2s_new_channel(&tx_chan_cfg, &s_tx_chan, &s_rx_chan);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed: %s", esp_err_to_name(ret));
        return ret;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = {
            .sample_rate_hz = REC_SAMPLE_RATE,
            .clk_src        = I2S_CLK_SRC_DEFAULT,
            .mclk_multiple  = MCLK_MULTIPLE,
        },
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = CFG_AUDIO_MIC_MCLK_GPIO,
            .bclk = CFG_AUDIO_MIC_BCK_GPIO,
            .ws   = CFG_AUDIO_MIC_WS_GPIO,
            .dout = GPIO_NUM_9,
            .din  = CFG_AUDIO_MIC_DIN_GPIO,
            .invert_flags = {
                .mclk_inv = false, .bclk_inv = false, .ws_inv = false,
            },
        },
    };

    /* 初始化和使能 TX */
    ret = i2s_channel_init_std_mode(s_tx_chan, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "TX init_std_mode failed: %s", esp_err_to_name(ret));
        return ret;
    }
    i2s_channel_enable(s_tx_chan);

    /* 初始化和使能 RX */
    ret = i2s_channel_init_std_mode(s_rx_chan, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "RX init_std_mode failed: %s", esp_err_to_name(ret));
        return ret;
    }
    i2s_channel_enable(s_rx_chan);

    ESP_LOGI(TAG, "I2S0 full-duplex OK: %dHz %d-bit (mclk=%d bck=%d ws=%d din=%d)",
             REC_SAMPLE_RATE, REC_BIT_WIDTH,
             CFG_AUDIO_MIC_MCLK_GPIO, CFG_AUDIO_MIC_BCK_GPIO,
             CFG_AUDIO_MIC_WS_GPIO, CFG_AUDIO_MIC_DIN_GPIO);
    return ESP_OK;
}

/* ══════════════════════════════════════════════════════════════════
 * ES8311 初始化（esp_codec_dev 高级 API）
 * ══════════════════════════════════════════════════════════════════ */
esp_err_t audio_manager_init_codec(i2c_master_bus_handle_t i2c_bus)
{
    if (!i2c_bus) return ESP_ERR_INVALID_ARG;

    /* I2C 控制接口 */
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port       = I2C_NUM_0,
        .addr       = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = i2c_bus,
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (!ctrl_if) { ESP_LOGE(TAG, "Failed to create I2C ctrl"); return ESP_FAIL; }

    /* I2S 数据接口 */
    audio_codec_i2s_cfg_t i2s_cfg = {
        .port      = I2S_NUM_0,
        .rx_handle = s_rx_chan,
        .tx_handle = s_tx_chan,
        .clk_src   = 0,  /* 使用默认时钟源 */
    };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (!data_if) { ESP_LOGE(TAG, "Failed to create I2S data"); return ESP_FAIL; }

    /* GPIO 接口 */
    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();

    /* ES8311 配置 */
    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if     = ctrl_if,
        .gpio_if     = gpio_if,
        .codec_mode  = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .master_mode = false,
        .use_mclk    = true,
        .pa_pin      = -1,
        .pa_reverted = false,
        .hw_gain     = {
            .pa_voltage          = 5.0,
            .codec_dac_voltage   = 3.3,
            .pa_gain             = 0.0,
        },
        .mclk_div    = MCLK_MULTIPLE,
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&es8311_cfg);
    if (!codec_if) { ESP_LOGE(TAG, "es8311_codec_new failed"); return ESP_FAIL; }

    /* 顶层 codec 设备 */
    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = codec_if,
        .data_if  = data_if,
    };
    s_codec = esp_codec_dev_new(&dev_cfg);
    if (!s_codec) { ESP_LOGE(TAG, "esp_codec_dev_new failed"); return ESP_FAIL; }

    /* 打开 codec */
    esp_codec_dev_sample_info_t sample_cfg = {
        .bits_per_sample = I2S_DATA_BIT_WIDTH_16BIT,
        .channel         = REC_CHANNELS,
        .channel_mask    = 0x03,
        .sample_rate     = REC_SAMPLE_RATE,
    };
    esp_err_t ret = esp_codec_dev_open(s_codec, &sample_cfg);
    if (ret != ESP_OK) { ESP_LOGE(TAG, "esp_codec_dev_open failed: %d", ret); return ret; }

    /* 设置麦克风增益 30dB */
    esp_codec_dev_set_in_gain(s_codec, 30.0f);

    s_codec_ready = true;
    ESP_LOGI(TAG, "ES8311 codec ready (esp_codec_dev, fs=%d Hz, gain=30dB)", REC_SAMPLE_RATE);
    return ESP_OK;
}

/* ══════════════════════════════════════════════════════════════════
 * 单一常驻音频采集链
 *
 * I2S RX 只能由这里读取：待机帧送 WakeNet，唤醒后同一批帧写入
 * 20 秒录音缓冲。这样不会出现唤醒任务和录音任务争抢 DMA 帧。
 * ══════════════════════════════════════════════════════════════════ */
static esp_err_t wake_word_init(void)
{
    s_sr_models = esp_srmodel_init("model");
    if (!s_sr_models) {
        ESP_LOGW(TAG, "WakeNet model partition is unavailable; touch recording remains usable");
        return ESP_ERR_NOT_FOUND;
    }

    char *model_name = esp_srmodel_filter(s_sr_models, ESP_WN_PREFIX,
                                          "nihaoxiaoan");
    if (!model_name) {
        ESP_LOGW(TAG, "WakeNet model wn9_nihaoxiaoan_tts2 not found");
        return ESP_ERR_NOT_FOUND;
    }

    s_wakenet = esp_wn_handle_from_name(model_name);
    if (!s_wakenet) {
        ESP_LOGE(TAG, "WakeNet interface unavailable for %s", model_name);
        return ESP_FAIL;
    }

    s_wakenet_data = s_wakenet->create(model_name, DET_MODE_95);
    if (!s_wakenet_data) {
        ESP_LOGE(TAG, "WakeNet create failed for %s", model_name);
        s_wakenet = NULL;
        return ESP_ERR_NO_MEM;
    }

    int frame_samples = s_wakenet->get_samp_chunksize(s_wakenet_data);
    if (frame_samples < 80 || frame_samples > 2048) {
        ESP_LOGE(TAG, "WakeNet invalid frame size: %d", frame_samples);
        s_wakenet->destroy(s_wakenet_data);
        s_wakenet_data = NULL;
        s_wakenet = NULL;
        return ESP_ERR_INVALID_SIZE;
    }

    s_wakenet_frame_samples = frame_samples;
    s_wake_ready = true;
    s_wake_enabled = true;
    ESP_LOGI(TAG, "Local wake ready: 你好小安 (%s, %d samples/frame)",
             model_name, frame_samples);
    return ESP_OK;
}

static void recording_complete_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        audio_recording_complete_cb_t cb = s_recording_complete_cb;
        if (cb) cb();
    }
}

static void capture_task(void *arg)
{
    (void)arg;
    unsigned read_issue_count = 0;
    int64_t last_issue_log_us = 0;

    for (;;) {
        if (!s_codec_ready) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        size_t bytes_read = 0;
        esp_err_t ret = i2s_channel_read(s_rx_chan,
            s_capture_stereo, s_capture_bytes, &bytes_read,
            100);
        if (ret != ESP_OK || bytes_read != s_capture_bytes) {
            read_issue_count++;
            int64_t now_us = esp_timer_get_time();
            if (read_issue_count == 1 || now_us - last_issue_log_us >= 5000000LL) {
                ESP_LOGW(TAG, "I2S read issue #%u: %s, bytes=%u/%u",
                         read_issue_count, esp_err_to_name(ret),
                         (unsigned)bytes_read, (unsigned)s_capture_bytes);
                last_issue_log_us = now_us;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        bool recording = false;
        size_t offset = 0;
        portENTER_CRITICAL(&s_audio_state_mux);
        recording = s_recording;
        if (recording) {
            s_capture_writing = true;
            offset = s_rec_len;
        }
        portEXIT_CRITICAL(&s_audio_state_mux);

        if (recording) {
            size_t copy_len = s_capture_bytes;
            if (offset + copy_len > REC_BUF_SIZE) copy_len = REC_BUF_SIZE - offset;
            if (copy_len > 0) memcpy(s_rec_buf + offset, s_capture_stereo, copy_len);

            bool auto_completed = false;
            const char *complete_reason = "limit";
            size_t total = offset + copy_len;
            int64_t now_us = esp_timer_get_time();
            int64_t elapsed_us = now_us - s_record_started_us;
            int frame_rms = audio_frame_rms_slot_dc(
                s_capture_stereo, s_wakenet_frame_samples,
                s_record_mic_slot);
            bool vad_speech = false;
            if (s_endpoint_vad && s_wakenet_frame_samples >= REC_VAD_FRAME_SAMPLES) {
                for (int i = 0; i < REC_VAD_FRAME_SAMPLES; i++) {
                    s_wake_mono[i] = s_capture_stereo[i * REC_CHANNELS +
                                                       s_record_mic_slot];
                }
                vad_speech = vad_process_with_trigger(s_endpoint_vad,
                                                       s_wake_mono) == VAD_SPEECH;
            }
            const bool speech_frame = s_endpoint_vad ? vad_speech :
                                      frame_rms >= (s_vad_speech_seen ?
                                                    REC_VAD_KEEP_RMS : REC_VAD_START_RMS);

            if (!s_vad_speech_seen && speech_frame) {
                if (++s_vad_start_run >= REC_VAD_START_FRAMES) {
                    s_vad_speech_seen = true;
                    s_vad_last_voice_us = now_us;
                }
            } else if (!s_vad_speech_seen) {
                s_vad_start_run = 0;
            } else if (speech_frame) {
                s_vad_last_voice_us = now_us;
            }

            portENTER_CRITICAL(&s_audio_state_mux);
            s_rec_len = total;
            if (s_recording && (total >= REC_BUF_SIZE ||
                    elapsed_us >= REC_MAX_SECONDS * 1000000LL)) {
                s_recording = false;
                auto_completed = true;
                complete_reason = "limit";
                s_last_end_reason = AUDIO_RECORD_END_LIMIT;
            } else if (s_recording && s_vad_speech_seen &&
                    elapsed_us >= REC_MIN_SUBMIT_US &&
                    now_us - s_vad_last_voice_us >= REC_SILENCE_AFTER_US) {
                s_recording = false;
                auto_completed = true;
                complete_reason = "silence";
                s_last_end_reason = AUDIO_RECORD_END_SILENCE;
            } else if (s_recording && !s_vad_speech_seen &&
                    elapsed_us >= REC_NO_SPEECH_TIMEOUT_US) {
                s_recording = false;
                auto_completed = true;
                complete_reason = "no_speech";
                s_last_end_reason = AUDIO_RECORD_END_NO_SPEECH;
            }
            s_capture_writing = false;
            portEXIT_CRITICAL(&s_audio_state_mux);

            if (auto_completed) {
                ESP_LOGI(TAG, "Recording auto-complete: %u bytes (%s, %.1f sec, rms=%d)",
                         (unsigned)total, complete_reason,
                         (double)elapsed_us / 1000000.0, frame_rms);
                if (s_complete_task) xTaskNotifyGive(s_complete_task);
            }
            continue;
        }

        if (!s_wake_ready || !s_wake_enabled || !s_wakenet || !s_wakenet_data) {
            continue;
        }
        audio_wake_guard_cb_t guard_cb = s_wake_guard_cb;
        if (guard_cb && guard_cb()) {
            continue;
        }

        int left_rms = audio_frame_rms_slot_dc(
            s_capture_stereo, s_wakenet_frame_samples, 0);
        int right_rms = audio_frame_rms_slot_dc(
            s_capture_stereo, s_wakenet_frame_samples, 1);
        int active_slot = right_rms > left_rms ? 1 : 0;
        for (int i = 0; i < s_wakenet_frame_samples; i++) {
            s_wake_mono[i] = s_capture_stereo[i * 2 + active_slot];
        }

        if (s_wakenet->detect(s_wakenet_data, s_wake_mono) == WAKENET_DETECTED) {
            s_wake_enabled = false;
            s_preferred_mic_slot = active_slot;
            ESP_LOGI(TAG, "Wake word detected: 你好小安 (slot=%s)",
                     active_slot ? "right" : "left");
            audio_wake_word_cb_t cb = s_wake_word_cb;
            if (cb) cb();
            else s_wake_enabled = true;
        }
    }
}

/* ══════════════════════════════════════════════════════════════════
 * Public API
 * ══════════════════════════════════════════════════════════════════ */

esp_err_t audio_manager_init(void)
{
    esp_err_t ret = i2s_init();
    if (ret != ESP_OK) return ret;

    s_rec_buf = heap_caps_malloc(REC_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_rec_buf) {
        ESP_LOGE(TAG, "Failed to alloc rec buf (%d bytes)", REC_BUF_SIZE);
        return ESP_ERR_NO_MEM;
    }

    /* WakeNet failure must not disable the existing touch-to-talk path. */
    esp_err_t wake_ret = wake_word_init();
    if (wake_ret != ESP_OK) {
        s_wake_ready = false;
        s_wake_enabled = false;
        s_wakenet_frame_samples = 512;
        ESP_LOGW(TAG, "Local wake disabled: %s", esp_err_to_name(wake_ret));
    }

    s_capture_bytes = (size_t)s_wakenet_frame_samples * REC_CHANNELS * sizeof(int16_t);
    s_capture_stereo = heap_caps_malloc(s_capture_bytes,
                                        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_wake_mono = heap_caps_malloc((size_t)s_wakenet_frame_samples * sizeof(int16_t),
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_capture_stereo || !s_wake_mono) {
        ESP_LOGE(TAG, "Failed to allocate continuous audio frames");
        return ESP_ERR_NO_MEM;
    }

    s_endpoint_vad = vad_create_with_param(VAD_MODE_1, REC_SAMPLE_RATE,
                                            REC_VAD_FRAME_MS,
                                            192, 96);
    if (s_endpoint_vad) {
        ESP_LOGI(TAG, "Endpoint VAD ready: 30ms frames, 2.5s final silence");
    } else {
        ESP_LOGW(TAG, "Endpoint VAD unavailable; using RMS fallback");
    }

    if (xTaskCreate(recording_complete_task, "audio_done", 8192,
                    NULL, 5, &s_complete_task) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create audio completion task");
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(capture_task, "audio_capture", 8192,
                    NULL, 6, &s_capture_task) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create continuous audio capture task");
        vTaskDelete(s_complete_task);
        s_complete_task = NULL;
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Audio pipeline ready (wake=%s, record=%ds, mclk=%d bck=%d ws=%d din=%d)",
             s_wake_ready ? "你好小安" : "off", REC_MAX_SECONDS,
             CFG_AUDIO_MIC_MCLK_GPIO, CFG_AUDIO_MIC_BCK_GPIO,
             CFG_AUDIO_MIC_WS_GPIO, CFG_AUDIO_MIC_DIN_GPIO);
    return ESP_OK;
}

esp_err_t audio_manager_start_recording(void)
{
    if (!s_rx_chan || !s_rec_buf || !s_capture_task || !s_codec_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_audio_state_mux);
    if (s_recording || s_capture_writing) {
        portEXIT_CRITICAL(&s_audio_state_mux);
        return ESP_ERR_INVALID_STATE;
    }
    s_rec_len = 0;
    s_record_started_us = esp_timer_get_time();
    s_vad_speech_seen = false;
    s_vad_last_voice_us = s_record_started_us;
    s_vad_start_run = 0;
    if (s_endpoint_vad) vad_reset_trigger(s_endpoint_vad);
    s_record_mic_slot = s_preferred_mic_slot ? 1 : 0;
    s_last_end_reason = AUDIO_RECORD_END_MANUAL;
    s_wake_enabled = false;
    s_recording = true;
    portEXIT_CRITICAL(&s_audio_state_mux);
    ESP_LOGI(TAG, "Recording started (max %d sec)", REC_MAX_SECONDS);
    return ESP_OK;
}

esp_err_t audio_manager_stop_recording(uint8_t **pcm_data, size_t *pcm_len)
{
    if (pcm_data) *pcm_data = NULL;
    if (pcm_len) *pcm_len = 0;

    portENTER_CRITICAL(&s_audio_state_mux);
    bool has_audio = s_recording || s_capture_writing || s_rec_len > 0;
    if (s_recording) s_last_end_reason = AUDIO_RECORD_END_MANUAL;
    s_recording = false;
    portEXIT_CRITICAL(&s_audio_state_mux);
    if (!has_audio) return ESP_ERR_INVALID_STATE;

    for (int wait = 0; s_capture_writing && wait < 100; wait++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    size_t len;
    portENTER_CRITICAL(&s_audio_state_mux);
    len = s_rec_len;
    portEXIT_CRITICAL(&s_audio_state_mux);

    if (pcm_data && pcm_len && len > 0) {
        uint8_t *data = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (data) {
            memcpy(data, s_rec_buf, len);
            *pcm_data = data;
            *pcm_len  = len;
            portENTER_CRITICAL(&s_audio_state_mux);
            s_rec_len = 0;
            portEXIT_CRITICAL(&s_audio_state_mux);
            ESP_LOGI(TAG, "Recording stopped: %u bytes (%.1f sec)",
                     (unsigned)len,
                     (double)len / (REC_SAMPLE_RATE * sizeof(int16_t) * REC_CHANNELS));
            return ESP_OK;
        }
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&s_audio_state_mux);
    s_rec_len = 0;
    portEXIT_CRITICAL(&s_audio_state_mux);
    return ESP_OK;
}

esp_err_t audio_manager_cancel_recording(void)
{
    return audio_manager_stop_recording(NULL, NULL);
}

void audio_manager_set_recording_complete_cb(audio_recording_complete_cb_t cb)
{
    s_recording_complete_cb = cb;
}

void audio_manager_set_wake_word_cb(audio_wake_word_cb_t cb)
{
    s_wake_word_cb = cb;
}

void audio_manager_set_wake_guard_cb(audio_wake_guard_cb_t cb)
{
    s_wake_guard_cb = cb;
}

void audio_manager_set_wake_enabled(bool enabled)
{
    s_wake_enabled = enabled && s_wake_ready;
}

bool audio_manager_wake_word_ready(void)
{
    return s_wake_ready;
}

size_t audio_manager_recorded_bytes(void) { return s_rec_len; }
bool audio_manager_is_recording(void)   { return s_recording; }
int audio_manager_get_mic_slot(void)    { return s_preferred_mic_slot ? 1 : 0; }
audio_record_end_reason_t audio_manager_last_end_reason(void)
{
    portENTER_CRITICAL(&s_audio_state_mux);
    audio_record_end_reason_t reason = s_last_end_reason;
    portEXIT_CRITICAL(&s_audio_state_mux);
    return reason;
}
bool audio_manager_recording_had_speech(void)
{
    portENTER_CRITICAL(&s_audio_state_mux);
    bool seen = s_vad_speech_seen;
    portEXIT_CRITICAL(&s_audio_state_mux);
    return seen;
}
