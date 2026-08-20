#pragma once

/*
 * K230 client bridge.
 *
 * P4 uses USB CDC only for K230 patrol/image traffic.
 */

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum {
    K230_AUTHORIZED = 0,
    K230_UNKNOWN,
    K230_NO_FACE,
    K230_REGISTERED,
    K230_READY,
    K230_USER_LIST,
    K230_DELETED,
    K230_DELETE_FAIL,
    K230_NO_DATABASE,
} k230_result_type_t;

typedef void (*k230_result_cb_t)(k230_result_type_t type,
                                 const char *name,
                                 float confidence,
                                 int db_count,
                                 const char *users);

typedef void (*k230_image_cb_t)(const uint8_t *jpeg,
                                size_t jpeg_len,
                                uint32_t seq);

esp_err_t k230_client_init(void);
void k230_client_set_image_callback(k230_image_cb_t cb);

/* Wait for the latest JPEG emitted by the K230 patrol script over USB CDC.
 * On success *jpeg_out is heap-allocated; caller must free().
 */
esp_err_t k230_patrol_capture(uint8_t **jpeg_out, size_t *jpeg_len);

/* Wait only for a complete JPEG emitted after this call begins.  Unlike the
 * ordinary capture API, this never returns a pre-existing TTL-valid cache.
 * On success *jpeg_out is heap-allocated; caller must free().
 */
esp_err_t k230_patrol_capture_fresh(uint8_t **jpeg_out, size_t *jpeg_len);

bool k230_usb_connected(void);
const char *k230_transport_name(void);
