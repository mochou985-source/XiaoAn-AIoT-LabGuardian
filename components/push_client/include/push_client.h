#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef void (*push_result_cb_t)(bool delivered, void *user_ctx);

/* Create the serialized push worker state. */
esp_err_t push_client_init(void);

/* While paused, at most two meaningful notifications are retained and sent
 * later.  Voice/VLM code uses this to avoid a second TLS handshake. */
/* Returns false when pausing found an HTTPS push already in flight. */
bool push_client_set_paused(bool paused);
bool push_client_is_busy(void);
/* Real-time-safe busy snapshot: never waits for the push mutex.  If the mutex
 * is momentarily owned, conservatively reports busy. */
bool push_client_is_busy_nonblocking(void);
void push_client_kick(void);

/* Server酱推送告警到手机。返回 true 表示已进入串行发送队列。 */
bool push_alert_to_phone(const char *title, const char *content);

/* 带最终 HTTP 结果回调的版本。delivered 仅在服务端返回 200 时为 true。 */
bool push_alert_to_phone_with_result(const char *title, const char *content,
                                     push_result_cb_t cb, void *user_ctx);
