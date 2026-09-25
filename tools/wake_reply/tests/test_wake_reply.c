#include <assert.h>
#include <stdio.h>
#include "audio_manager.h"
#include "wake_reply.h"

/* Linker symbols model the immutable embedded asset; production WAV/PCM and
 * SHA256 are validated separately by validate_asset.py. */
__asm__(".section .rdata,\"dr\"\n"
        ".global _binary_wake_reply_pcm_start\n"
        "_binary_wake_reply_pcm_start:\n.zero 53760\n"
        ".global _binary_wake_reply_pcm_end\n"
        "_binary_wake_reply_pcm_end:\n.text\n");
struct audio_pcm_stream { int unused; } stream;
static int began, ended, stopped, writes, delays, check, cancel_at;
static int begin_error, write_error, end_error;
static size_t bytes;
static void reset(void)
{
    began=ended=stopped=writes=delays=check=cancel_at=0;
    begin_error=write_error=end_error=0; bytes=0;
}
static bool cancelled(void *user)
{
    (void)user;
    return cancel_at && ++check >= cancel_at;
}
esp_err_t audio_manager_pcm_stream_begin(uint32_t rate, audio_pcm_stream_t **out)
{
    assert(rate==24000); began++;
    *out=begin_error?NULL:&stream;
    return begin_error?ESP_FAIL:ESP_OK;
}
esp_err_t audio_manager_pcm_stream_write(audio_pcm_stream_t *value,const uint8_t *data,size_t length)
{
    assert(value==&stream && data && length<=960 && !(length&1));
    writes++;
    if (write_error) return ESP_FAIL;
    bytes+=length;
    return ESP_OK;
}
esp_err_t audio_manager_pcm_stream_end(audio_pcm_stream_t *value)
{
    assert(value==&stream); ended++;
    return end_error?ESP_FAIL:ESP_OK;
}
esp_err_t audio_manager_stop_playback(void) {stopped++;return ESP_OK;}
void vTaskDelay(int ticks) {assert(ticks==20);delays++;}
int main(void)
{
    reset();assert(wake_reply_play(cancelled,NULL)==ESP_OK);
    assert(began==1&&ended==1&&!stopped&&bytes==53760&&delays==5);
    reset();cancel_at=1;assert(wake_reply_play(cancelled,NULL)==ESP_ERR_INVALID_STATE);
    assert(!began&&!ended&&!writes);
    reset();cancel_at=2;assert(wake_reply_play(cancelled,NULL)==ESP_ERR_INVALID_STATE);
    assert(began==1&&ended==1&&stopped==1&&!writes);
    reset();cancel_at=6;assert(wake_reply_play(cancelled,NULL)==ESP_ERR_INVALID_STATE);
    assert(writes==4&&ended==1&&stopped==1&&bytes==3840);
    reset();begin_error=1;assert(wake_reply_play(cancelled,NULL)==ESP_FAIL);
    assert(began==1&&!ended&&!writes);
    reset();write_error=1;assert(wake_reply_play(cancelled,NULL)==ESP_FAIL);
    assert(ended==1&&stopped==1&&!bytes);
    reset();end_error=1;assert(wake_reply_play(cancelled,NULL)==ESP_FAIL);
    assert(ended==1&&!delays);
    reset();cancel_at=59;assert(wake_reply_play(cancelled,NULL)==ESP_ERR_INVALID_STATE);
    assert(ended==1&&bytes==53760&&delays==1);
    puts("wake_reply: 8 playback/cancel/error regressions PASS");
}
