#pragma once

/* ================================================================
 * slave_ota — P4 端通过 SDIO 推送 C6 固件升级
 *
 * 从 P4 的 slave_fw flash 分区读取 C6 固件镜像，
 * 通过 ESP-Hosted 传输层推送到 C6 并激活。
 * 调用方在 WiFi+SDIO 链路就绪后调用一次即可。
 * ================================================================ */

#include "esp_err.h"

/* 执行 C6 固件 OTA（从 slave_fw 分区读取）。
 * 返回值：ESP_OK=升级成功 C6 已重启, ESP_ERR_NOT_FOUND=分区空,
 *         ESP_ERR_INVALID_STATE=版本相同跳过, ESP_FAIL=失败 */
esp_err_t slave_ota_perform(void);
