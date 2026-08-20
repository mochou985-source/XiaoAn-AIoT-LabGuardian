#include "storage_manager.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdmmc_cmd.h"

static const char *TAG = "StorageMgr";

/* ESP32-P4 Function EV Board v1.5 microSD, independent from ESP-Hosted SDIO slot1. */
#define LG_SDMMC_SLOT      SDMMC_HOST_SLOT_0
#define LG_SDMMC_CLK_GPIO  43
#define LG_SDMMC_CMD_GPIO  44
#define LG_SDMMC_D0_GPIO   39
#define LG_SDMMC_D1_GPIO   40
#define LG_SDMMC_D2_GPIO   41
#define LG_SDMMC_D3_GPIO   42

/*
 * Keep FAT 8.3 names because the current project sdkconfig uses
 * CONFIG_FATFS_LFN_NONE. JSON content keeps full readable fields.
 */
#define LG_ROOT_DIR        STORAGE_MANAGER_MOUNT_POINT "/LG"
#define LG_EVENTS_DIR      STORAGE_MANAGER_MOUNT_POINT "/LG/EVT"
#define LG_REPORTS_DIR     STORAGE_MANAGER_MOUNT_POINT "/LG/RPT"

static bool s_mounted = false;
static sdmmc_card_t *s_card = NULL;
static SemaphoreHandle_t s_lock;
static uint32_t s_event_file_hint;
static bool s_event_file_hint_valid;
static storage_status_t s_status = {
    .mounted = false,
    .status_text = "Evidence storage offline",
};

static void mkdir_if_needed(const char *path)
{
    if (mkdir(path, 0775) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir failed: %s errno=%d", path, errno);
    }
}

static void json_escape(FILE *f, const char *s)
{
    if (!s) return;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        switch (*p) {
        case '\\': fputs("\\\\", f); break;
        case '"':  fputs("\\\"", f); break;
        case '\n': fputs("\\n", f); break;
        case '\r': fputs("\\r", f); break;
        case '\t': fputs("\\t", f); break;
        default:
            if (*p < 0x20) fprintf(f, "\\u%04x", *p);
            else fputc(*p, f);
            break;
        }
    }
}

/* stdio may accept buffered writes and report ENOSPC/EIO only during flush or
 * close.  Never advertise a half-written JSON file as valid evidence. */
static esp_err_t finish_json_file(FILE *f, const char *path)
{
    if (!f || !path) return ESP_ERR_INVALID_ARG;

    int write_errno = ferror(f) ? (errno ? errno : EIO) : 0;
    if (fflush(f) != 0 && write_errno == 0) {
        write_errno = errno ? errno : EIO;
    }
    if (fclose(f) != 0 && write_errno == 0) {
        write_errno = errno ? errno : EIO;
    }

    if (write_errno != 0) {
        ESP_LOGE(TAG, "SD JSON write failed: %s errno=%d", path, write_errno);
        if (remove(path) != 0 && errno != ENOENT) {
            ESP_LOGW(TAG, "Could not remove partial SD file: %s errno=%d",
                     path, errno);
        }
        return ESP_FAIL;
    }
    return ESP_OK;
}

static int64_t now_boot_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* Build a FAT 8.3 event name without overwriting earlier evidence.  Boot time
 * alone repeats after every reset and its old 28-bit form eventually wrapped;
 * probing while the SD mutex is held gives each event a free slot. */
static bool make_unique_event_path_locked(char *path, size_t path_size,
                                          int64_t boot_ms)
{
    if (!path || path_size == 0) return false;
    if (!s_event_file_hint_valid) {
        s_event_file_hint = (uint32_t)boot_ms & 0x0FFFFFFFU;
        s_event_file_hint_valid = true;
    }

    struct stat st;
    for (unsigned attempt = 0; attempt < 4096; ++attempt) {
        uint32_t id = s_event_file_hint & 0x0FFFFFFFU;
        snprintf(path, path_size, LG_EVENTS_DIR "/E%07lX.JSN",
                 (unsigned long)id);
        s_event_file_hint = (id + 1U) & 0x0FFFFFFFU;
        if (stat(path, &st) != 0 && errno == ENOENT) return true;
    }

    ESP_LOGE(TAG, "No free FAT event filename after 4096 probes");
    path[0] = '\0';
    return false;
}

static void make_time_fields(char *iso, size_t iso_len, char *date, size_t date_len)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (tv.tv_sec > 1000000000LL) {
        struct tm t;
        localtime_r(&tv.tv_sec, &t);
        strftime(iso, iso_len, "%Y-%m-%d %H:%M:%S", &t);
        strftime(date, date_len, "%Y%m%d", &t);
    } else {
        snprintf(iso, iso_len, "boot+%lldms", (long long)now_boot_ms());
        snprintf(date, date_len, "BOOT");
    }
}

static void refresh_capacity_locked(void)
{
    uint64_t total = 0, free_b = 0;
    if (s_mounted && esp_vfs_fat_info(STORAGE_MANAGER_MOUNT_POINT, &total, &free_b) == ESP_OK) {
        s_status.total_bytes = total;
        s_status.free_bytes = free_b;
    }
    s_status.mounted = s_mounted;
    if (s_mounted) {
        snprintf(s_status.status_text, sizeof(s_status.status_text),
                 "Evidence storage online %.1fGB free",
                 (double)s_status.free_bytes / (1024.0 * 1024.0 * 1024.0));
    } else {
        snprintf(s_status.status_text, sizeof(s_status.status_text), "Evidence storage offline");
    }
}

esp_err_t storage_manager_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        ESP_LOGE(TAG, "Failed to create SD mutex");
        return ESP_ERR_NO_MEM;
    }
    if (s_mounted) return ESP_OK;

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = LG_SDMMC_SLOT;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT; /* 20MHz: stable for contest demos. */

    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.clk = LG_SDMMC_CLK_GPIO;
    slot_config.cmd = LG_SDMMC_CMD_GPIO;
    slot_config.d0 = LG_SDMMC_D0_GPIO;
    slot_config.d1 = LG_SDMMC_D1_GPIO;
    slot_config.d2 = LG_SDMMC_D2_GPIO;
    slot_config.d3 = LG_SDMMC_D3_GPIO;
    slot_config.width = 4;
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    const esp_vfs_fat_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    esp_err_t ret = esp_vfs_fat_sdmmc_mount(STORAGE_MANAGER_MOUNT_POINT,
                                            &host, &slot_config,
                                            &mount_config, &s_card);
    if (ret != ESP_OK) {
        s_mounted = false;
        refresh_capacity_locked();
        ESP_LOGW(TAG, "SD card mount skipped: %s", esp_err_to_name(ret));
        return ret;
    }

    snprintf(s_status.card_name, sizeof(s_status.card_name), "%s",
             s_card && s_card->cid.name[0] ? s_card->cid.name : "microSD");

    mkdir_if_needed(LG_ROOT_DIR);
    mkdir_if_needed(LG_EVENTS_DIR);
    mkdir_if_needed(LG_REPORTS_DIR);
    mkdir_if_needed(STORAGE_MANAGER_KB_DIR);
    /* Publish availability only after the directory contract is ready. */
    s_mounted = true;
    refresh_capacity_locked();
    ESP_LOGI(TAG, "%s (%s)", s_status.status_text, s_status.card_name);
    return ESP_OK;
}

bool storage_manager_is_available(void)
{
    return s_mounted;
}

void storage_manager_get_status(storage_status_t *out)
{
    if (!out) return;
    bool locked = !s_lock || xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) == pdTRUE;
    if (locked) {
        refresh_capacity_locked();
        *out = s_status;
        if (s_lock) xSemaphoreGive(s_lock);
    } else {
        /* Never give a mutex that this task failed to acquire; owner checking
         * can otherwise assert and reboot. */
        memset(out, 0, sizeof(*out));
        out->mounted = s_mounted;
        snprintf(out->status_text, sizeof(out->status_text), "Evidence storage busy");
    }
}

void storage_manager_get_status_text(char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    storage_status_t status;
    storage_manager_get_status(&status);
    snprintf(out, out_size, "%s", status.status_text);
}

bool storage_manager_acquire(uint32_t timeout_ms)
{
    if (!s_mounted || !s_lock) return false;
    return xSemaphoreTake(s_lock, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void storage_manager_release(void)
{
    if (s_lock) xSemaphoreGive(s_lock);
}

esp_err_t storage_manager_write_event(const char *category,
                                      int severity,
                                      const char *title,
                                      const char *content)
{
    if (!s_mounted) return ESP_ERR_INVALID_STATE;
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(600)) != pdTRUE) return ESP_ERR_TIMEOUT;

    char iso[32], date[16], path[192];
    make_time_fields(iso, sizeof(iso), date, sizeof(date));
    int64_t boot_ms = now_boot_ms();
    if (!make_unique_event_path_locked(path, sizeof(path), boot_ms)) {
        if (s_lock) xSemaphoreGive(s_lock);
        return ESP_ERR_NOT_FOUND;
    }

    FILE *f = fopen(path, "w");
    if (!f) {
        if (s_lock) xSemaphoreGive(s_lock);
        return ESP_FAIL;
    }
    fprintf(f, "{\n");
    fprintf(f, "  \"schema\":\"labguardian.event.v1\",\n");
    fprintf(f, "  \"time\":\""); json_escape(f, iso); fprintf(f, "\",\n");
    fprintf(f, "  \"boot_ms\":%lld,\n", (long long)boot_ms);
    fprintf(f, "  \"category\":\""); json_escape(f, category); fprintf(f, "\",\n");
    fprintf(f, "  \"severity\":%d,\n", severity);
    fprintf(f, "  \"title\":\""); json_escape(f, title); fprintf(f, "\",\n");
    fprintf(f, "  \"content\":\""); json_escape(f, content); fprintf(f, "\"\n");
    fprintf(f, "}\n");
    esp_err_t write_ret = finish_json_file(f, path);

    refresh_capacity_locked();
    if (s_lock) xSemaphoreGive(s_lock);
    if (write_ret != ESP_OK) return write_ret;
    ESP_LOGI(TAG, "Evidence event saved: %s", path);
    return ESP_OK;
}

esp_err_t storage_manager_write_report(const char *title,
                                       const char *summary,
                                       const char *content)
{
    if (!s_mounted) return ESP_ERR_INVALID_STATE;
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(800)) != pdTRUE) return ESP_ERR_TIMEOUT;

    char iso[32], date[16], path[192], temp_path[192];
    make_time_fields(iso, sizeof(iso), date, sizeof(date));
    snprintf(path, sizeof(path), LG_REPORTS_DIR "/%s.JSN", date);
    snprintf(temp_path, sizeof(temp_path), LG_REPORTS_DIR "/NEW.JSN");

    FILE *f = fopen(temp_path, "w");
    if (!f) {
        if (s_lock) xSemaphoreGive(s_lock);
        return ESP_FAIL;
    }
    fprintf(f, "{\n");
    fprintf(f, "  \"schema\":\"labguardian.report.v1\",\n");
    fprintf(f, "  \"time\":\""); json_escape(f, iso); fprintf(f, "\",\n");
    fprintf(f, "  \"title\":\""); json_escape(f, title); fprintf(f, "\",\n");
    fprintf(f, "  \"summary\":\""); json_escape(f, summary); fprintf(f, "\",\n");
    fprintf(f, "  \"content\":\""); json_escape(f, content); fprintf(f, "\"\n");
    fprintf(f, "}\n");
    esp_err_t write_ret = finish_json_file(f, temp_path);
    if (write_ret == ESP_OK) {
        /* FATFS rename does not replace an existing destination.  Keep the
         * completed temp file until the final rename succeeds. */
        if (remove(path) != 0 && errno != ENOENT) {
            ESP_LOGE(TAG, "Could not replace report: %s errno=%d", path, errno);
            write_ret = ESP_FAIL;
        } else if (rename(temp_path, path) != 0) {
            ESP_LOGE(TAG, "Could not publish report: %s -> %s errno=%d",
                     temp_path, path, errno);
            write_ret = ESP_FAIL;
        }
    }

    refresh_capacity_locked();
    if (s_lock) xSemaphoreGive(s_lock);
    if (write_ret != ESP_OK) return write_ret;
    ESP_LOGI(TAG, "Evidence report saved: %s", path);
    return ESP_OK;
}
