#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

/* Local immutable MiMo/Bingtang recording: 我在。 PCM16LE mono, 24000 Hz.
 * Caller owns voice arbitration and disables WakeNet before entering.
 * Do not hold the UI or voice-control lock across play: this blocks until
 * audio drain/clock restore. Callback may acquire that control lock.
 * Cancellation also calls audio_manager_stop_playback() from the control
 * path, interrupting the bounded audio queue while this task is waiting.
 * Returns ESP_OK only after the full reply and a short quiet tail completed.
 * Never performs network I/O and never starts/re-enables recording/WakeNet. */
typedef bool (*wake_reply_cancel_fn_t)(void *user);
esp_err_t wake_reply_play(wake_reply_cancel_fn_t cancelled, void *user);
size_t wake_reply_pcm_size(void);
const char *wake_reply_voice(void);
