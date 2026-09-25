#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

/* Cancellation is cooperative. Network reads poll at 1 s; connection/header
 * setup remains bounded by the 10 s socket timeout. No foreign task deletes
 * an HTTP handle while its owner is using it. */
typedef bool (*voice_cancel_fn_t)(void *user);
typedef esp_err_t (*voice_sse_fn_t)(const char *data, size_t len, void *user);

esp_err_t voice_http_sse_post(const char *host, const char *path,
                            const char *api_key, const char *json,
                            voice_sse_fn_t on_data,
                            voice_cancel_fn_t cancelled, void *user);
