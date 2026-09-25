#pragma once
#include <stddef.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef esp_err_t (*face_storage_read_fn)(void *user, size_t offset, void *out, size_t length);
/* ESP_OK only after every byte was read successfully and found erased.
 * INVALID_STATE means nonblank; any read error propagates. No write API. */
esp_err_t face_storage_check_blank(size_t size, face_storage_read_fn read, void *user);
#ifdef __cplusplus
}
#endif
