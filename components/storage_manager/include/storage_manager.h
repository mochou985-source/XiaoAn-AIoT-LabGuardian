#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_MANAGER_MOUNT_POINT "/sdcard"
#define STORAGE_MANAGER_KB_DIR      STORAGE_MANAGER_MOUNT_POINT "/LG/KB"

typedef struct {
    bool mounted;
    uint64_t total_bytes;
    uint64_t free_bytes;
    char card_name[32];
    char status_text[96];
} storage_status_t;

esp_err_t storage_manager_init(void);
bool storage_manager_is_available(void);
void storage_manager_get_status(storage_status_t *out);
void storage_manager_get_status_text(char *out, size_t out_size);

/* Serialize direct FATFS readers with evidence/report writers.  The SD card
 * is shared by several product features and the current FatFs configuration
 * does not provide a pool of VFS file locks. */
bool storage_manager_acquire(uint32_t timeout_ms);
void storage_manager_release(void);

esp_err_t storage_manager_write_event(const char *category,
                                      int severity,
                                      const char *title,
                                      const char *content);

esp_err_t storage_manager_write_report(const char *title,
                                       const char *summary,
                                       const char *content);

#ifdef __cplusplus
}
#endif
