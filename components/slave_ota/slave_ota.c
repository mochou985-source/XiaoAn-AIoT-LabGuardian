/* ================================================================
 * slave_ota.c — 从 slave_fw 分区 OTA 升级 C6 固件
 *
 * 参考 esp_hosted 官方 examples/host_performs_slave_ota
 * ================================================================ */

#include "slave_ota.h"
#include <string.h>
#include <inttypes.h>
#include "esp_log.h"
#include "esp_partition.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "eh_host_cp_ota.h"
#include "eh_host_sys.h"
#include "eh_host_api_types.h"
#include "esp_app_format.h"
#include "esp_app_desc.h"

/* C6 reset pin on ESP32-P4-Function-EV-Board (active low) */
#define C6_RESET_GPIO  54

static const char *TAG = "SlaveOTA";

#define CHUNK_SIZE      1500
#define PARTITION_LABEL "slave_fw"

/* ── 检查分区是否有有效固件（非全 0xFF） ── */
static esp_err_t partition_has_data(const esp_partition_t *part)
{
    uint8_t buf[256];
    for (size_t off = 0; off < 1024 && off < part->size; off += sizeof(buf)) {
        size_t n = (1024 - off > sizeof(buf)) ? sizeof(buf) : (1024 - off);
        if (esp_partition_read(part, off, buf, n) != ESP_OK) return ESP_FAIL;
        for (size_t i = 0; i < n; i++) {
            if (buf[i] != 0xFF) return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

/* ── 解析 ESP 镜像头，获取固件大小和版本 ── */
static esp_err_t parse_header(const esp_partition_t *part,
                               size_t *fw_size, char *version, size_t vlen)
{
    esp_image_header_t       img_hdr;
    esp_image_segment_header_t seg_hdr;
    esp_app_desc_t           app_desc;

    if (esp_partition_read(part, 0, &img_hdr, sizeof(img_hdr)) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read image header");
        return ESP_FAIL;
    }
    if (img_hdr.magic != ESP_IMAGE_HEADER_MAGIC) {
        ESP_LOGW(TAG, "No valid image in '%s' (magic 0x%02x) — OTA skipped",
                 part->label, img_hdr.magic);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "Image: %d segments, hash=%d", img_hdr.segment_count, img_hdr.hash_appended);

    /* 计算总大小并提取版本 */
    size_t off = sizeof(img_hdr);
    size_t total = sizeof(img_hdr);
    *version = '\0';

    for (int i = 0; i < img_hdr.segment_count; i++) {
        if (esp_partition_read(part, off, &seg_hdr, sizeof(seg_hdr)) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to read segment %d", i);
            return ESP_FAIL;
        }
        total += sizeof(seg_hdr) + seg_hdr.data_len;
        off += sizeof(seg_hdr) + seg_hdr.data_len;

        if (i == 0) {
            size_t desc_off = sizeof(img_hdr) + sizeof(seg_hdr);
            if (esp_partition_read(part, desc_off, &app_desc, sizeof(app_desc)) == ESP_OK) {
                strncpy(version, app_desc.version, vlen - 1);
                ESP_LOGI(TAG, "Firmware: %s v%s", app_desc.project_name, app_desc.version);
            }
        }
    }

    /* 16 字节对齐 + 校验和字节 + SHA256（若有） */
    total = (total + 15) & ~15;  /* align */
    total += 1;                   /* checksum */
    if (img_hdr.hash_appended) {
        total = (total + 15) & ~15;
        total += 32;
    }

    *fw_size = total;
    ESP_LOGI(TAG, "Firmware size: %u bytes", (unsigned)total);
    return ESP_OK;
}

/* ══════════════════════════════════════════════════════════════════
 * Public API
 * ══════════════════════════════════════════════════════════════════ */
esp_err_t slave_ota_perform(void)
{
    esp_err_t ret;

    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, PARTITION_LABEL);
    if (!part) {
        ESP_LOGE(TAG, "Partition '%s' not found", PARTITION_LABEL);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Found partition '%s' (%" PRIu32 " bytes)", part->label, part->size);

    /* 检查是否空分区 */
    if (partition_has_data(part) != ESP_OK) {
        ESP_LOGI(TAG, "Partition empty — OTA skipped");
        return ESP_ERR_NOT_FOUND;
    }

    /* 解析镜像头 */
    size_t fw_size = 0;
    char new_ver[32] = {0};
    ret = parse_header(part, &fw_size, new_ver, sizeof(new_ver));
    if (ret != ESP_OK) {
        return ret;
    }

    /* 版本比较 — 只在 C6 报告 0.0.0（无有效固件）时才 OTA。
     * eh_cp_wifi_sta 的 app_desc.version 可能与 eh_host 报告的格式
     * 不一致，因此不比较版本号字符串，只判断是否已运行 esp-hosted。 */
    eh_host_coprocessor_fwver_t cur_ver = {0};
    if (eh_host_sys_get_cp_fw_version(&cur_ver) == ESP_OK) {
        ESP_LOGI(TAG, "Current C6 FW: %" PRIu32 ".%" PRIu32 ".%" PRIu32
                 "  (new image: %s)", cur_ver.major1, cur_ver.minor1,
                 cur_ver.patch1, new_ver);
        if (cur_ver.major1 != 0 || cur_ver.minor1 != 0 || cur_ver.patch1 != 0) {
            ESP_LOGI(TAG, "C6 already has valid esp-hosted firmware — OTA skipped");
            return ESP_ERR_INVALID_STATE;
        }
        ESP_LOGW(TAG, "C6 reports 0.0.0 (no valid firmware) — will OTA");
    } else {
        ESP_LOGW(TAG, "Cannot read C6 version, proceeding anyway");
    }

    /* ── 开始 OTA ── */
    ESP_LOGI(TAG, "=== Starting C6 OTA: %u bytes ===", (unsigned)fw_size);
    ret = eh_host_cp_ota_begin();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "OTA begin failed: %d", ret);
        return ESP_FAIL;
    }

    uint8_t chunk[CHUNK_SIZE];
    size_t offset = 0;
    int pct = -1;
    while (offset < fw_size) {
        size_t n = (fw_size - offset > CHUNK_SIZE) ? CHUNK_SIZE : (fw_size - offset);
        if (esp_partition_read(part, offset, chunk, n) != ESP_OK) {
            ESP_LOGE(TAG, "Partition read failed at offset %u", (unsigned)offset);
            eh_host_cp_ota_end();
            return ESP_FAIL;
        }
        if (eh_host_cp_ota_write(chunk, n) != ESP_OK) {
            ESP_LOGE(TAG, "OTA write failed at offset %u", (unsigned)offset);
            eh_host_cp_ota_end();
            return ESP_FAIL;
        }
        offset += n;
        int new_pct = (int)(offset * 100 / fw_size);
        if (new_pct / 10 != pct / 10) {
            pct = new_pct;
            ESP_LOGI(TAG, "OTA progress: %d%%", pct);
        }
    }

    ret = eh_host_cp_ota_end();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "OTA end failed: %d", ret);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "OTA complete — activating new firmware...");
    ret = eh_host_cp_ota_activate();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "OTA activate failed: %d (C6 may need manual reset)", ret);
    }

    /* Reset C6 via GPIO to apply new firmware */
    ESP_LOGI(TAG, "Resetting C6 via GPIO[%d]...", C6_RESET_GPIO);
    gpio_reset_pin(C6_RESET_GPIO);
    gpio_set_direction(C6_RESET_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(C6_RESET_GPIO, 0);   /* assert reset (active low) */
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_set_level(C6_RESET_GPIO, 1);   /* release reset */
    vTaskDelay(pdMS_TO_TICKS(500));     /* wait for C6 to boot */

    ESP_LOGI(TAG, "C6 OTA done! New FW: %s — C6 reset, host should re-init", new_ver);
    return ESP_OK;
}
