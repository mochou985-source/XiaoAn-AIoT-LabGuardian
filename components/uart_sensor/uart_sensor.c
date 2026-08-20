/* ================================================================
 * uart_sensor.c — S3 传感器 UART1 接收
 * ----------------------------------------------------------------
 * RX=GPIO4 (S3 TX 接这里), TX=GPIO5, 115200bps
 * 每行 JSON 解析后调用注册的回调
 * ================================================================ */

#include "uart_sensor.h"

#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "cJSON.h"

static const char *TAG = "UART_SENSOR";
#define UART_NUM    UART_NUM_3
#define UART_RX     GPIO_NUM_4
#define UART_TX     GPIO_NUM_5
#define UART_BAUD   115200
#define BUF_SIZE    512

static uart_sensor_cb_t s_cb     = NULL;
static volatile bool    s_inited = false;

static void handle_line(const char *line)
{
    if (!line || line[0] != '{') {
        ESP_LOGD(TAG, "Skip non-JSON UART line");
        return;
    }

    cJSON *root = cJSON_Parse(line);
    if (!root) {
        ESP_LOGW(TAG, "Sensor JSON parse failed (len=%u)",
                 (unsigned)strlen(line));
        return;
    }

    sensor_data_t data = {0};

    cJSON *jtemp   = cJSON_GetObjectItem(root, "temp");
    cJSON *jhum    = cJSON_GetObjectItem(root, "humidity");
    cJSON *jsmoke  = cJSON_GetObjectItem(root, "smoke");
    cJSON *jco2    = cJSON_GetObjectItem(root, "co2");
    cJSON *jtvoc   = cJSON_GetObjectItem(root, "tvoc");
    cJSON *juptime = cJSON_GetObjectItem(root, "s3_uptime_ms");
    cJSON *jseq    = cJSON_GetObjectItem(root, "s3_seq");
    cJSON *jquality = cJSON_GetObjectItem(root, "s3_quality_flags");
    cJSON *jwarmup = cJSON_GetObjectItem(root, "s3_warmup_pct");

    if (!cJSON_IsNumber(jtemp) && !cJSON_IsNumber(jhum) &&
        !cJSON_IsNumber(jsmoke) && !cJSON_IsNumber(jco2) &&
        !cJSON_IsNumber(jtvoc)) {
        ESP_LOGW(TAG, "Sensor JSON has no supported numeric payload (len=%u)",
                 (unsigned)strlen(line));
        cJSON_Delete(root);
        return;
    }

    data.source = SENSOR_SOURCE_UART_S3;
    if (cJSON_IsNumber(jtemp))  { data.temperature = (float)jtemp->valuedouble; data.payload_mask |= SENSOR_PAYLOAD_TEMP; }
    if (cJSON_IsNumber(jhum))   { data.humidity = (float)jhum->valuedouble; data.payload_mask |= SENSOR_PAYLOAD_HUM; }
    if (cJSON_IsNumber(jsmoke)) { data.smoke_raw = (uint16_t)jsmoke->valueint; data.payload_mask |= SENSOR_PAYLOAD_SMOKE; }
    if (cJSON_IsNumber(jco2))   { data.co2_ppm = (uint16_t)jco2->valueint; data.payload_mask |= SENSOR_PAYLOAD_CO2; }
    if (cJSON_IsNumber(jtvoc))  { data.tvoc_ppb = (uint16_t)jtvoc->valueint; data.payload_mask |= SENSOR_PAYLOAD_TVOC; }
    if (cJSON_IsNumber(juptime) && juptime->valuedouble >= 0.0) {
        data.source_uptime_ms = (uint32_t)juptime->valuedouble;
        data.source_uptime_valid = true;
    }
    if (cJSON_IsNumber(jseq) && jseq->valuedouble >= 0.0) {
        data.source_sequence = (uint32_t)jseq->valuedouble;
        data.source_sequence_valid = true;
    }
    if (cJSON_IsNumber(jquality) && jquality->valuedouble >= 0.0) {
        data.source_quality_flags = (uint32_t)jquality->valuedouble;
        data.source_quality_valid = true;
    }
    if (cJSON_IsNumber(jwarmup) && jwarmup->valuedouble >= 0.0 && jwarmup->valuedouble <= 100.0) {
        data.source_warmup_pct = (uint8_t)jwarmup->valuedouble;
        data.source_warmup_valid = true;
    }

    cJSON_Delete(root);

    /* Legacy people/motion/csi_var keys may still arrive from S3, but are
     * deliberately ignored.  An uncalibrated single CSI link must not be
     * presented as a trustworthy people counter. */
    ESP_LOGI(TAG, "T=%.1f H=%.1f smoke=%d co2=%d tvoc=%d",
             (double)data.temperature, (double)data.humidity,
             data.smoke_raw, data.co2_ppm, data.tvoc_ppb);

    if (s_cb) s_cb(&data);
}

static void uart_sensor_task(void *arg)
{
    uint8_t *buf = malloc(BUF_SIZE);
    char    *line = malloc(BUF_SIZE);   /* 移到堆，避免占用任务栈 */
    if (!buf || !line) {
        ESP_LOGE(TAG, "OOM");
        free(buf); free(line);
        vTaskDelete(NULL);
        return;
    }

    int line_len = 0;
    bool collecting_json = false;

    while (1) {
        int len = uart_read_bytes(UART_NUM, buf, BUF_SIZE - 1,
                                  pdMS_TO_TICKS(100));
        if (len > 0) {
            ESP_LOGD(TAG, "RX %d bytes", len);
        }
        for (int i = 0; i < len; i++) {
            uint8_t c = buf[i];
            if (c == '\n' || c == '\r') {
                if (line_len > 0) {
                    line[line_len] = '\0';
                    handle_line(line);
                    line_len = 0;
                }
                collecting_json = false;
            } else if (!collecting_json) {
                if (c == '{') {
                    collecting_json = true;
                    line[line_len++] = (char)c;
                }
            } else if (c == 0) {
                /* Ignore NUL noise on the UART line. */
            } else if (c >= 0x20 && c <= 0x7e && line_len < BUF_SIZE - 1) {
                line[line_len++] = (char)c;
            } else {
                /* 行过长，丢弃并重置 */
                ESP_LOGW(TAG, "UART JSON line noise/too long, resync");
                line_len = 0;
                collecting_json = false;
            }
        }
    }
}

esp_err_t uart_sensor_init(uart_sensor_cb_t cb)
{
    s_cb = cb;

    uart_config_t cfg = {
        .baud_rate  = UART_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
    };
    ESP_ERROR_CHECK(uart_param_config(UART_NUM, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM, UART_TX, UART_RX,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM, BUF_SIZE * 2, 0, 0, NULL, 0));

    xTaskCreate(uart_sensor_task, "uart_sensor", 6144, NULL, 5, NULL);

    s_inited = true;
    ESP_LOGI(TAG, "UART3 init: RX=GPIO%d TX=GPIO%d %dbps",
             UART_RX, UART_TX, UART_BAUD);
    return ESP_OK;
}

/* ── 向 S3 下发执行器命令（文本行 + '\n'）─────────────────────── */
void uart_sensor_send_cmd(const char *cmd)
{
    if (!s_inited || !cmd) return;
    uart_write_bytes(UART_NUM, cmd, strlen(cmd));
    uart_write_bytes(UART_NUM, "\n", 1);
    ESP_LOGI(TAG, "→S3 cmd: %s", cmd);
}
