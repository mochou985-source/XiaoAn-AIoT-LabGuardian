#include "face_storage_guard.h"
#include <stdint.h>

esp_err_t face_storage_check_blank(size_t size, face_storage_read_fn read, void *user)
{
    if (!size || !read) return ESP_ERR_INVALID_ARG;
    uint8_t buffer[512];
    for (size_t offset = 0; offset < size;) {
        size_t length = size - offset;
        if (length > sizeof(buffer)) length = sizeof(buffer);
        esp_err_t ret = read(user, offset, buffer, length);
        if (ret != ESP_OK) return ret;
        for (size_t i = 0; i < length; ++i)
            if (buffer[i] != 0xff) return ESP_ERR_INVALID_STATE;
        offset += length;
    }
    return ESP_OK;
}
