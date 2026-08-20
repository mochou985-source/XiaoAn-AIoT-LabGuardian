/* ================================================================
 * synth6988.c — SYN6988 语音合成模块驱动
 *
 * UART1, 9600bps, 8N1
 * 帧格式: FD 00 lenHi lenLo CMD ENC [GBK文本]
 * 中文用 GBK 硬编码（esp-idf iconv 不支持 GBK）
 * ================================================================ */

#include "synth6988.h"
#include "project_config.h"

#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "Synth6988";

#define UART_NUM   UART_NUM_1
#define UART_TX    CFG_AUDIO_SYN6988_TX_GPIO

/* Keep short raw safety phrases at the same moderate level as UTF-8 speech.
 * The previous 10/10 default made fallback phrases noticeably louder than
 * the assistant and was uncomfortable at close range. */
static uint8_t s_volume = 7;

/* ── GBK 硬编码常用短语 ── */
static const char GBK_RISK[]     = {0xD7,0xA2,0xD2,0xE2,0xA3,0xAC,0xBC,0xEC,0xB2,0xE2,0xB5,0xBD,0xB0,0xB2,0xC8,0xAB,0xB7,0xE7,0xCF,0xD5}; // 注意，检测到安全风险
static const char GBK_NOPHONE[]  = {0xC7,0xEB,0xCE,0xF0,0xCD,0xE6,0xCA,0xD6,0xBB,0xFA};                 // 请勿玩手机
static const char GBK_WEARPPE[]  = {0xC7,0xEB,0xB4,0xA9,0xB4,0xF7,0xB7,0xC0,0xBB,0xA4,0xD7,0xB0,0xB1,0xB8}; // 请穿戴防护装备
static const char GBK_SPILL[]    = {0xBC,0xEC,0xB2,0xE2,0xB5,0xBD,0xD2,0xBA,0xCC,0xE5,0xD0,0xB9,0xC2,0xA9}; // 检测到液体泄漏
static const char GBK_WELCOME[]  = {0xBB,0xB6,0xD3,0xAD};                                              // 欢迎
static const char GBK_DENIED[]   = {0xCE,0xB4,0xCA,0xDA,0xC8,0xA8,0xC8,0xCB,0xD4,0xB1};                // 未授权人员
static const char GBK_CO2HI[]    = {0xB6,0xFE,0xD1,0xF5,0xBB,0xAF,0xCC,0xBC,0xC5,0xA8,0xB6,0xC8,0xB9,0xFD,0xB8,0xDF}; // 二氧化碳浓度过高
static const char GBK_SMOKE[]    = {0xBC,0xEC,0xB2,0xE2,0xB5,0xBD,0xD1,0xCC,0xCE,0xED,0xA3,0xAC,0xC7,0xEB,0xC1,0xA2,0xBC,0xB4,0xBC,0xEC,0xB2,0xE9}; // 检测到烟雾，请立即检查
static const char GBK_VOICE[]    = {0xC7,0xEB,0xB2,0xE9,0xBF,0xB4,0xCA,0xD6,0xBB,0xFA};                                // 请查看手机

/* ── 同类告警 10 秒去重 ── */
typedef struct {
    const char *tag;
    int64_t     last_ms;
} dedup_t;
static dedup_t s_dedup[8];
static int     s_dedup_cnt = 0;

static bool dedup_ok(const char *tag)
{
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < s_dedup_cnt; i++) {
        if (strcmp(s_dedup[i].tag, tag) == 0) {
            if ((now - s_dedup[i].last_ms) < 10000000) return false;
            s_dedup[i].last_ms = now;
            return true;
        }
    }
    if (s_dedup_cnt < 8) {
        s_dedup[s_dedup_cnt].tag = tag;
        s_dedup[s_dedup_cnt].last_ms = now;
        s_dedup_cnt++;
    }
    return true;
}

/* ── 发送 GBK 帧 ── */
static void send_gbk(const char *gbk, int len)
{
    uint8_t frame[260];
    int dl = len + 2;
    frame[0] = 0xFD;
    frame[1] = (dl >> 8) & 0xFF;
    frame[2] = dl & 0xFF;
    frame[3] = 0x01;
    frame[4] = 0x01;
    memcpy(&frame[5], gbk, len);
    uart_write_bytes(UART_NUM, frame, 5 + len);
}

/* ══════════════════════════════════════════════════════════════════ */

esp_err_t synth6988_init(void)
{
    uart_config_t uart_cfg = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
    };
    uart_param_config(UART_NUM, &uart_cfg);
    uart_set_pin(UART_NUM, UART_TX, CFG_AUDIO_SYN6988_RX_GPIO,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_driver_install(UART_NUM, 256, 512, 0, NULL, 0);

    uint8_t vol_cmd[] = {0xFD, 0x00, 0x03, 0x01, 0x04, s_volume};
    uart_write_bytes(UART_NUM, vol_cmd, sizeof(vol_cmd));
    uart_wait_tx_done(UART_NUM, pdMS_TO_TICKS(200));
    vTaskDelay(pdMS_TO_TICKS(200));

    ESP_LOGI(TAG, "SYN6988 ready (GPIO%d)", UART_TX);
    return ESP_OK;
}

void synth6988_speak(const char *text)
{
    if (!text || !text[0]) return;
    if (!dedup_ok(text)) return;

    /* 中文短语匹配 */
    if      (strstr(text, "risk"))    send_gbk(GBK_RISK, sizeof(GBK_RISK));
    else if (strstr(text, "phone"))   send_gbk(GBK_NOPHONE, sizeof(GBK_NOPHONE));
    else if (strstr(text, "ppe"))     send_gbk(GBK_WEARPPE, sizeof(GBK_WEARPPE));
    else if (strstr(text, "spill"))   send_gbk(GBK_SPILL, sizeof(GBK_SPILL));
    else if (strstr(text, "welcome")) send_gbk(GBK_WELCOME, sizeof(GBK_WELCOME));
    else if (strstr(text, "denied"))  send_gbk(GBK_DENIED, sizeof(GBK_DENIED));
    else if (strstr(text, "co2"))     send_gbk(GBK_CO2HI, sizeof(GBK_CO2HI));
    else if (strstr(text, "smoke"))   send_gbk(GBK_SMOKE, sizeof(GBK_SMOKE));
    else if (strstr(text, "voice"))   send_gbk(GBK_VOICE, sizeof(GBK_VOICE));
    else                              send_gbk(text, (int)strlen(text));

    ESP_LOGI(TAG, "Speak: '%s'", text);
}

void synth6988_stop(void)
{
    uint8_t cmd[] = {0xFD, 0x00, 0x01, 0x02};
    uart_write_bytes(UART_NUM, cmd, sizeof(cmd));
    uart_wait_tx_done(UART_NUM, pdMS_TO_TICKS(200));
}

void synth6988_set_volume(uint8_t vol)
{
    if (vol > 15) vol = 15;
    s_volume = vol;
    uint8_t cmd[] = {0xFD, 0x00, 0x03, 0x01, 0x04, vol};
    uart_write_bytes(UART_NUM, cmd, sizeof(cmd));
    uart_wait_tx_done(UART_NUM, pdMS_TO_TICKS(200));
}

/* 阻塞等待 SYN6988 播完：读 UART RX 直到收到 0x4F（standby）或超时。
 * SYN6988 播放结束后主动发 0x4F；连接 GPIO18 → SYN6988 TX 后生效。
 * timeout_ms 建议 12000（12 秒，足够最长语音）。 */
void synth6988_wait_done(uint32_t timeout_ms)
{
    uint8_t buf;
    while (timeout_ms > 0) {
        uint32_t poll = timeout_ms < 200 ? timeout_ms : 200;
        int n = uart_read_bytes(UART_NUM, &buf, 1, pdMS_TO_TICKS(poll));
        if (n > 0 && buf == 0x4F) return;   /* standby — 播完了（接了状态线才有）*/
        timeout_ms -= poll;
    }
    /* 超时：继续（容错，防止 RX 未接时永远卡住） */
}
