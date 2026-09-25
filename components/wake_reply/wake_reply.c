#include "wake_reply.h"
#include "audio_manager.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdint.h>

extern const uint8_t reply_start[] asm("_binary_wake_reply_pcm_start");
extern const uint8_t reply_end[] asm("_binary_wake_reply_pcm_end");

size_t wake_reply_pcm_size(void) { return (size_t)(reply_end - reply_start); }
const char *wake_reply_voice(void) { return "冰糖"; }

static bool is_cancelled(wake_reply_cancel_fn_t cancelled, void *user)
{
    return cancelled && cancelled(user);
}

esp_err_t wake_reply_play(wake_reply_cancel_fn_t cancelled, void *user)
{
    size_t length = wake_reply_pcm_size();
    if (!length || (length & 1) || length > 144000) return ESP_ERR_INVALID_SIZE;
    if (is_cancelled(cancelled, user)) return ESP_ERR_INVALID_STATE;
    audio_pcm_stream_t *stream = NULL;
    esp_err_t ret = audio_manager_pcm_stream_begin(24000, &stream);
    if (ret != ESP_OK) return ret;
    /* Check again after begin: a cancellation before audio ownership must
     * not be erased by the audio driver's new-stream initialization. */
    for (size_t offset = 0; offset < length;) {
        if (is_cancelled(cancelled, user)) {
            ret = ESP_ERR_INVALID_STATE;
            break;
        }
        size_t chunk = length - offset;
        if (chunk > 960) chunk = 960;  /* 20 ms PCM per cancellation check */
        ret = audio_manager_pcm_stream_write(stream, reply_start + offset, chunk);
        if (ret != ESP_OK) break;
        offset += chunk;
    }
    if (ret != ESP_OK) audio_manager_stop_playback();
    esp_err_t ended = audio_manager_pcm_stream_end(stream);
    if (ret == ESP_OK) ret = ended;
    if (ret != ESP_OK) return ret;
    /* The audio manager already drains I2S DMA. Keep wake disabled while
     * room/speaker decay settles, so ASR does not start on our own reply. */
    for (int i = 0; i < 5; ++i) {
        if (is_cancelled(cancelled, user)) return ESP_ERR_INVALID_STATE;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return is_cancelled(cancelled, user) ? ESP_ERR_INVALID_STATE : ESP_OK;
}
