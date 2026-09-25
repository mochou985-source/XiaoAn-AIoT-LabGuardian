/* ================================================================
 * uart_sensor.c — S3 传感器 UART3 接收
 * ----------------------------------------------------------------
 * RX=GPIO4 (S3 TX 接这里), TX=GPIO5, 115200bps
 * 每行 JSON 解析后调用注册的回调
 * ================================================================ */

#include "uart_sensor.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include "esp_timer.h"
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
static portMUX_TYPE s_diag_mux=portMUX_INITIALIZER_UNLOCKED;
static uart_sensor_diagnostics_t s_diag;
static uint32_t s_ping_nonce,s_last_pong_nonce;
static int64_t s_ping_sent_ms;

void uart_sensor_get_diagnostics(uart_sensor_diagnostics_t *out)
{
    if(!out) return;
    portENTER_CRITICAL(&s_diag_mux);*out=s_diag;portEXIT_CRITICAL(&s_diag_mux);
}
static void rejected(void)
{
    portENTER_CRITICAL(&s_diag_mux);s_diag.rejected_frames++;portEXIT_CRITICAL(&s_diag_mux);
}
static bool decimal_u32(const char *text,uint32_t *value)
{
    if(!text||!text[0]) return false;
    uint64_t number=0;
    for(const char *p=text;*p;p++) {
        if(*p<'0'||*p>'9') return false;
        number=number*10+(unsigned)(*p-'0');
        if(number>UINT32_MAX) return false;
    }
    *value=(uint32_t)number;return true;
}

static bool number_in_range(const cJSON *j, double min, double max, bool integer)
{
    return cJSON_IsNumber(j) && isfinite(j->valuedouble) && j->valuedouble >= min &&
           j->valuedouble <= max && (!integer || floor(j->valuedouble) == j->valuedouble);
}

/* The sensor wire format is a flat object. Reject nesting before cJSON
 * recursion so a bounded 512-byte bad frame cannot exhaust the UART stack. */
static bool flat_object(const char *line)
{
    bool quoted=false, escaped=false;
    unsigned braces=0;
    for (const char *p=line; *p; ++p) {
        if (quoted) {
            if (escaped) escaped=false;
            else if (*p=='\\') escaped=true;
            else if (*p=='"') quoted=false;
            continue;
        }
        if (*p=='"') { quoted=true; continue; }
        if (*p=='[' || *p==']') return false;
        if (*p=='{' && ++braces>1) return false;
        if (*p=='}') { if(braces!=1) return false; --braces; }
    }
    return !quoted && braces==0;
}

static void handle_line(const char *line)
{
    if(line && strncmp(line,"PONG:",5)==0) {
        uint32_t nonce=0;int64_t now=esp_timer_get_time()/1000;
        if(decimal_u32(line+5,&nonce) && nonce==s_ping_nonce && nonce!=s_last_pong_nonce &&
           s_ping_sent_ms>0 && now>=s_ping_sent_ms && now-s_ping_sent_ms<=5000) {
            s_last_pong_nonce=nonce;
            portENTER_CRITICAL(&s_diag_mux);
            s_diag.pong_count++;s_diag.last_pong_ms=now;
            portEXIT_CRITICAL(&s_diag_mux);
            ESP_LOGI(TAG,"S3 bidirectional PING/PONG confirmed, nonce=%lu",(unsigned long)nonce);
        }
        return;
    }
    if (!line || line[0] != '{' || !flat_object(line)) {
        rejected();
        ESP_LOGD(TAG, "Skip non-JSON UART line");
        return;
    }

    cJSON *root = cJSON_ParseWithOpts(line, NULL, true);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        rejected();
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

    /* Reject malformed fields before narrowing casts; a negative ADC value
     * must not wrap to 65535 and become an apparent fire alarm. */
    if ((jtemp && !number_in_range(jtemp,-40,125,false)) ||
        (jhum && !number_in_range(jhum,0,100,false)) ||
        (jsmoke && !number_in_range(jsmoke,0,4095,true)) ||
        (jco2 && !number_in_range(jco2,0,65535,true)) ||
        (jtvoc && !number_in_range(jtvoc,0,65535,true)) ||
        (juptime && !number_in_range(juptime,0,4294967295.0,true)) ||
        (jseq && !number_in_range(jseq,0,4294967295.0,true)) ||
        (jquality && !number_in_range(jquality,0,4294967295.0,true)) ||
        (jwarmup && !number_in_range(jwarmup,0,100,true))) {
        cJSON_Delete(root);
        rejected();
        ESP_LOGW(TAG, "Sensor packet has invalid ranges/types");
        return;
    }
    data.timestamp_ms = esp_timer_get_time() / 1000;

    if (!cJSON_IsNumber(jtemp) && !cJSON_IsNumber(jhum) &&
        !cJSON_IsNumber(jsmoke) && !cJSON_IsNumber(jco2) &&
        !cJSON_IsNumber(jtvoc) && !(cJSON_IsNumber(jseq) && cJSON_IsNumber(juptime))) {
        rejected();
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

    if(data.source_quality_valid) {
        uint32_t flags=data.source_quality_flags;
        if(flags&SENSOR_QUALITY_DHT_INVALID) data.payload_mask&=~(SENSOR_PAYLOAD_TEMP|SENSOR_PAYLOAD_HUM);
        if(flags&(SENSOR_QUALITY_MQ_INVALID|SENSOR_QUALITY_MQ_WARMUP)) data.payload_mask&=~SENSOR_PAYLOAD_SMOKE;
        if(flags&(SENSOR_QUALITY_SGP_INVALID|SENSOR_QUALITY_SGP_WARMUP)) data.payload_mask&=~(SENSOR_PAYLOAD_CO2|SENSOR_PAYLOAD_TVOC);
    } else if(data.source_warmup_valid && data.source_warmup_pct<100) {
        data.payload_mask&=~(SENSOR_PAYLOAD_SMOKE|SENSOR_PAYLOAD_CO2|SENSOR_PAYLOAD_TVOC);
    }
    /* The old S3 quality score is not a flags bitset. Its failed-sensor
     * fallback values cannot prove fresh measurements; upgrade that sender. */
    if(!data.source_quality_valid && cJSON_GetObjectItem(root,"quality")) {
        data.source_quality_valid=true;data.source_quality_flags=0x80000000U;
    }
    cJSON_Delete(root);
    portENTER_CRITICAL(&s_diag_mux);
    s_diag.accepted_frames++;s_diag.last_frame_ms=data.timestamp_ms;
    portEXIT_CRITICAL(&s_diag_mux);

    /* Legacy people/motion/csi_var keys may still arrive from S3, but are
     * deliberately ignored.  An uncalibrated single CSI link must not be
     * presented as a trustworthy people counter. */
    ESP_LOGI(TAG,"frame seq=%lu mask=0x%02x flags=0x%lx warmup=%u%% (only mask fields are valid)",
        (unsigned long)data.source_sequence,data.payload_mask,(unsigned long)data.source_quality_flags,data.source_warmup_pct);
    ESP_LOGD(TAG, "T=%.1f H=%.1f smoke=%d co2=%d tvoc=%d",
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
    bool dropping_line = false;
    int64_t next_ping_ms=0,next_report_ms=0;

    while (1) {
        int64_t now=esp_timer_get_time()/1000;
        if(s_inited && now>=next_ping_ms) {
            if(++s_ping_nonce==0) ++s_ping_nonce;
            s_ping_sent_ms=now;
            char ping[48];snprintf(ping,sizeof(ping),"CMD:PING:%lu",(unsigned long)s_ping_nonce);
            uart_sensor_send_cmd(ping);
            portENTER_CRITICAL(&s_diag_mux);s_diag.ping_sent++;portEXIT_CRITICAL(&s_diag_mux);
            next_ping_ms=now+5000;
        }
        if(now>=next_report_ms) {
            uart_sensor_diagnostics_t diag;uart_sensor_get_diagnostics(&diag);
            ESP_LOGI(TAG,"link rx=%lu bytes frames=%lu rejected=%lu pong=%lu (S3 TX43->P4 RX4, S3 RX44<-P4 TX5, common GND)",
                (unsigned long)diag.rx_bytes,(unsigned long)diag.accepted_frames,
                (unsigned long)diag.rejected_frames,(unsigned long)diag.pong_count);
            next_report_ms=now+10000;
        }
        int len = uart_read_bytes(UART_NUM, buf, BUF_SIZE - 1,
                                  pdMS_TO_TICKS(100));
        if (len > 0) {
            portENTER_CRITICAL(&s_diag_mux);
            s_diag.rx_bytes+=(uint32_t)len;s_diag.last_rx_ms=esp_timer_get_time()/1000;
            portEXIT_CRITICAL(&s_diag_mux);
            ESP_LOGD(TAG, "RX %d bytes", len);
        }
        for (int i = 0; i < len; i++) {
            uint8_t c = buf[i];
            if (c == '\n' || c == '\r') {
                if (line_len > 0) {
                    line[line_len] = '\0';
                    portENTER_CRITICAL(&s_diag_mux);s_diag.lines++;portEXIT_CRITICAL(&s_diag_mux);
                    handle_line(line);
                    line_len = 0;
                }
                collecting_json = false;
                dropping_line = false;
            } else if (dropping_line) {
                continue;
            } else if (!collecting_json) {
                if (c == '{' || c == 'P') {
                    collecting_json = true;
                    line[line_len++] = (char)c;
                } else if (c != ' ' && c != '\t') {
                    dropping_line = true;
                }
            } else if (c == 0) {
                line_len=0; collecting_json=false; dropping_line=true;
            } else if (c >= 0x20 && c <= 0x7e && line_len < BUF_SIZE - 1) {
                line[line_len++] = (char)c;
            } else {
                /* 行过长，丢弃并重置 */
                rejected();
                ESP_LOGW(TAG, "UART JSON line noise/too long, resync");
                line_len = 0;
                collecting_json = false;
                dropping_line = true; /* never resync inside a damaged line */
            }
        }
    }
}

esp_err_t uart_sensor_init(uart_sensor_cb_t cb)
{
    s_cb = cb;
    if (s_inited) return ESP_OK;

    uart_config_t cfg = {
        .baud_rate  = UART_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
    };
    esp_err_t err = uart_param_config(UART_NUM, &cfg);
    if (err != ESP_OK) return err;
    err = uart_set_pin(UART_NUM, UART_TX, UART_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;
    err = uart_driver_install(UART_NUM, BUF_SIZE * 2, 0, 0, NULL, 0);
    if (err != ESP_OK) return err;
    if (xTaskCreate(uart_sensor_task, "uart_sensor", 6144, NULL, 5, NULL) != pdPASS) {
        uart_driver_delete(UART_NUM);
        return ESP_ERR_NO_MEM;
    }

    s_inited = true;
    ESP_LOGI(TAG, "UART3 init: RX=GPIO%d TX=GPIO%d %dbps",
             UART_RX, UART_TX, UART_BAUD);
    return ESP_OK;
}

/* ── 向 S3 下发执行器命令（文本行 + '\n'）─────────────────────── */
esp_err_t uart_sensor_send_cmd_checked(const char *cmd)
{
    if (!cmd) return ESP_ERR_INVALID_ARG;
    size_t len=strlen(cmd);
    if(!len || len>90 || strchr(cmd,'\n') || strchr(cmd,'\r')) return ESP_ERR_INVALID_ARG;
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    char packet[96];memcpy(packet,cmd,len);packet[len++]='\n';
    /* One driver call prevents a heartbeat from interleaving an alarm line. */
    if(uart_write_bytes(UART_NUM,packet,len)!=(int)len) return ESP_FAIL;
    portENTER_CRITICAL(&s_diag_mux);s_diag.tx_commands++;portEXIT_CRITICAL(&s_diag_mux);
    ESP_LOGD(TAG, "to S3 command: %s", cmd);
    return ESP_OK;
}

void uart_sensor_send_cmd(const char *cmd)
{
    (void)uart_sensor_send_cmd_checked(cmd);
}
