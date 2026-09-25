#pragma once

/* ================================================================
 * audio_manager — 语音输入 / 输出（I2S + ES8311）
 * ----------------------------------------------------------------
 * 录音：ES8311 ADC → I2S → PSRAM 缓冲区（16kHz/16bit/stereo）
 * WakeNet 会记住本次唤醒使用的有效时隙，main 从同一时隙抽取
 * 16kHz mono 上传 ASR，避免整段录音结束后被偶发噪声切换通道。
 * 播报：MiMo TTS 返回 PCM，ES8311 DAC → 扬声器播放
 *
 * GPIO 见 project_config.h 的 CFG_AUDIO_*。
 * ================================================================ */

#include "esp_err.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "driver/i2c_master.h"

typedef void (*audio_recording_complete_cb_t)(void);
typedef void (*audio_wake_word_cb_t)(void);
typedef bool (*audio_wake_guard_cb_t)(void);

typedef enum {
    AUDIO_RECORD_END_MANUAL = 0,
    AUDIO_RECORD_END_SILENCE,
    AUDIO_RECORD_END_NO_SPEECH,
    AUDIO_RECORD_END_LIMIT,
} audio_record_end_reason_t;

/* 初始化 I2S 录音（不含 ES8311，I2C 句柄通过 set_i2c_bus 注入） */
esp_err_t audio_manager_init(void);

/* 注入共享 I2C 总线句柄并初始化 ES8311 音频编解码器 */
esp_err_t audio_manager_init_codec(i2c_master_bus_handle_t i2c_bus);

/* 开始录音到 PSRAM 缓冲区（非阻塞，后台 DMA 持续写入） */
esp_err_t audio_manager_start_recording(void);

/* 停止录音，返回 stereo PCM 数据指针和字节数（调用方负责 free） */
esp_err_t audio_manager_stop_recording(uint8_t **pcm_data, size_t *pcm_len);

/* 丢弃当前录音；页面切换时使用，不会提交 ASR。 */
esp_err_t audio_manager_cancel_recording(void);

/* 达到绝对录音时限或缓冲区上限时通知业务层自动提交。 */
void audio_manager_set_recording_complete_cb(audio_recording_complete_cb_t cb);

/* 注册本地唤醒通知。回调运行在音频任务上下文，应只投递业务任务。 */
void audio_manager_set_wake_word_cb(audio_wake_word_cb_t cb);

/* 当 TTS 正在播报时返回 true，避免设备被自己的扬声器误唤醒。 */
void audio_manager_set_wake_guard_cb(audio_wake_guard_cb_t cb);

/* 暂停/恢复本地唤醒。录音开始时会自动暂停，业务结束后应恢复。 */
void audio_manager_set_wake_enabled(bool enabled);

/* “你好小安”模型和监听任务是否初始化成功。 */
bool audio_manager_wake_word_ready(void);

/* 返回最近一次成功唤醒使用的I2S时隙：0=left，1=right。
 * 未发生唤醒时返回板卡默认left，供触摸录音使用。 */
int audio_manager_get_mic_slot(void);

/* 最近一段录音的端点原因和VAD结果。业务层应拒绝NO_SPEECH，不能仅凭
 * 整段原始RMS把稳态噪声送到云端ASR。 */
audio_record_end_reason_t audio_manager_last_end_reason(void);
bool audio_manager_recording_had_speech(void);

/* 获取当前已录音字节数 */
size_t audio_manager_recorded_bytes(void);

/* 检查是否正在录音 */
bool audio_manager_is_recording(void);

/* ═══════════════════════════════════════════════════════════════
 * I2S 播放 API（通过 ES8311 DAC → 扬声器）
 * 输入格式：24kHz / 16bit / mono PCM（MiMo 默认）；显式 rate API 支持 16kHz
 * 内部自动转换为 stereo 后写入 I2S TX。
 * 播放期间录音暂停（共享 I2S 总线）。
 * ═══════════════════════════════════════════════════════════════ */

/* 阻塞播放：将 pcm_data（mono）复制并转 stereo 后通过 I2S TX 输出，
 * 函数返回时播放已完成。 */
esp_err_t audio_manager_play_pcm(const uint8_t *pcm_data, size_t pcm_len);

/* 非阻塞播放：内部启动 FreeRTOS 任务执行播放，函数立即返回。
 * 可用 audio_manager_is_playing() 查询状态。 */
esp_err_t audio_manager_play_pcm_async(const uint8_t *pcm_data, size_t pcm_len);

/* 查询是否正在播放 */
bool audio_manager_is_playing(void);

/* 非阻塞请求停止；工作任务会排除旧数据并恢复录音时钟，不强删任务。 */
esp_err_t audio_manager_stop_playback(void);

/* One producer must call end on every successfully opened stream, including
 * failure/cancel. PCM is copied into a bounded PSRAM queue. No AEC: recording
 * and wake detection are paused throughout playback (half duplex). */
typedef struct audio_pcm_stream audio_pcm_stream_t;
esp_err_t audio_manager_pcm_stream_begin(uint32_t sample_rate, audio_pcm_stream_t **out);
esp_err_t audio_manager_pcm_stream_write(audio_pcm_stream_t *stream, const uint8_t *pcm, size_t len);
esp_err_t audio_manager_pcm_stream_end(audio_pcm_stream_t *stream);
esp_err_t audio_manager_play_pcm_rate(const uint8_t *pcm, size_t len, uint32_t sample_rate);
