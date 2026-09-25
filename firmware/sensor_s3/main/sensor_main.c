#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/adc.h"
#include "driver/i2c.h"
#include "driver/uart.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "rom/ets_sys.h"
#include "sensor_protocol.h"
#include "sensor_timing.h"

#define UART_P4_NUM          UART_NUM_1
#define UART_P4_TX           GPIO_NUM_43
#define UART_P4_RX           GPIO_NUM_44
#define UART_P4_BAUD         115200

#define PUBLISH_INTERVAL_MS  2000
#define MQ2_WARMUP_S         60      /* Existing demo boot settling period; not a gas calibration. */
#define GAS_STABLE_S         180
#define SENSOR_LOOP_MS      1000    /* SGP30 IAQ algorithm requires one measurement per second. */
#define DHT_TEMP_OFFSET_C    (-2.5f)  /* board/case heat calibration; tune with a reference thermometer */
#define DHT_MAX_STEP_C       4.0f     /* reject impossible 2s temperature jumps */

#define DHT_GPIO_PIN         GPIO_NUM_4
#define MQ2_ADC_CHANNEL      ADC1_CHANNEL_6   /* GPIO7 */
#define SGP30_SDA_PIN        GPIO_NUM_9
#define SGP30_SCL_PIN        GPIO_NUM_10
#define I2C_PORT             I2C_NUM_0
#define SGP30_ADDR           0x58

#define BUZZER_GPIO          GPIO_NUM_2       /* low-active buzzer */
#define SERVO_GPIO           GPIO_NUM_1
#define FAN_PWM_GPIO         GPIO_NUM_41
#define FAN_DIR_GPIO         GPIO_NUM_42

#define SERVO_LEDC_TIMER     LEDC_TIMER_0
#define SERVO_LEDC_CHANNEL   LEDC_CHANNEL_0
#define SERVO_LEDC_MODE      LEDC_LOW_SPEED_MODE
#define SERVO_LEDC_FREQ_HZ   50
#define SERVO_LEDC_RES       LEDC_TIMER_14_BIT
#define SERVO_US_TO_DUTY(us) ((uint32_t)(us) * 16384U / 20000U)
#define SERVO_LOCKED_US      500
#define SERVO_OPEN_US        1500

#define FAN_LEDC_TIMER       LEDC_TIMER_1
#define FAN_LEDC_CHANNEL     LEDC_CHANNEL_1
#define FAN_LEDC_MODE        LEDC_LOW_SPEED_MODE
#define FAN_LEDC_FREQ_HZ     25000
#define FAN_LEDC_RES         LEDC_TIMER_10_BIT
#define FAN_DUTY_MAX         1023
#define FAN_START_BOOST_MS   650      /* brief full-duty kick to overcome small fan static friction */

static const char *TAG = "SENSOR";

typedef struct {
    float temperature;
    float humidity;
    int mq2_value;
    uint16_t co2;
    uint16_t tvoc;
    float raw_temperature;
    float raw_humidity;
    bool dht_ok;
    bool sgp_ok;
    bool gas_stable;
    bool mq2_ok;
    uint32_t quality_flags;
    uint8_t warmup_pct;
    uint32_t uptime_ms;
    uint32_t seq;
} sensor_frame_t;

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_uart_tx_lock;
static portMUX_TYPE s_dht_mux = portMUX_INITIALIZER_UNLOCKED;
static sensor_frame_t s_last = {
    .temperature = 0.0f,
    .humidity = 0.0f,
    .mq2_value = 0,
    .co2 = 400,
    .tvoc = 0,
};

static uint32_t fan_pct_to_duty(int pct)
{
    if (pct <= 0) return 0;
    if (pct >= 100) return FAN_DUTY_MAX;
    return (uint32_t)pct * FAN_DUTY_MAX / 100U;
}

static void uart_p4_init(void)
{
    uart_config_t cfg = {
        .baud_rate = UART_P4_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_param_config(UART_P4_NUM, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(UART_P4_NUM, UART_P4_TX, UART_P4_RX,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(UART_P4_NUM, 2048, 2048, 0, NULL, 0));
    ESP_LOGI(TAG, "UART configured: TX=%d RX=%d %dbps 8N1; peer not yet verified", UART_P4_TX, UART_P4_RX, UART_P4_BAUD);
}

static void i2c_init(void)
{
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = SGP30_SDA_PIN,
        .scl_io_num = SGP30_SCL_PIN,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = 100000,
    };
    ESP_ERROR_CHECK(i2c_param_config(I2C_PORT, &conf));
    ESP_ERROR_CHECK(i2c_driver_install(I2C_PORT, conf.mode, 0, 0, 0));
}

static esp_err_t sgp30_cmd(uint8_t a, uint8_t b)
{
    uint8_t cmd[2] = {a, b};
    return i2c_master_write_to_device(I2C_PORT, SGP30_ADDR, cmd, sizeof(cmd), pdMS_TO_TICKS(100));
}

static void sgp30_wait_ms(uint32_t minimum_ms)
{
    vTaskDelay((TickType_t)sensor_minimum_delay_ticks(minimum_ms, configTICK_RATE_HZ));
}

static bool sgp30_init(void)
{
    esp_err_t err = sgp30_cmd(0x20, 0x03);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SGP30 init command failed: %s (0x%x)", esp_err_to_name(err), (unsigned)err);
        return false;
    }
    sgp30_wait_ms(10); /* Datasheet Table 10: IAQ init maximum 10 ms. */
    ESP_LOGI(TAG, "SGP30 IAQ initialized; first 15s fixed 400ppm/0ppb is normal, settling continues");
    return true;
}

static uint8_t sgp30_crc8(const uint8_t *data, int len)
{
    uint8_t crc = 0xff;
    for (int i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static void sgp30_set_humidity_compensation(float temp_c, float rh_pct)
{
    if (rh_pct <= 0.0f || rh_pct > 100.0f || temp_c < -20.0f || temp_c > 80.0f) {
        return;
    }

    /* Sensirion fixed-point absolute humidity: g/m3 * 256. */
    float svp_hpa = 6.112f * expf((17.62f * temp_c) / (243.12f + temp_c));
    float ah_g_m3 = 216.7f * (rh_pct / 100.0f) * svp_hpa / (273.15f + temp_c);
    if (ah_g_m3 < 0.0f) ah_g_m3 = 0.0f;
    if (ah_g_m3 > 255.0f) ah_g_m3 = 255.0f;

    uint16_t ah_fixed = (uint16_t)(ah_g_m3 * 256.0f + 0.5f);
    uint8_t payload[5] = {
        0x20, 0x61,
        (uint8_t)(ah_fixed >> 8),
        (uint8_t)(ah_fixed & 0xff),
        0
    };
    payload[4] = sgp30_crc8(&payload[2], 2);
    esp_err_t err = i2c_master_write_to_device(I2C_PORT, SGP30_ADDR, payload, sizeof(payload), pdMS_TO_TICKS(100));
    /* Command 0x2061 may take 10 ms. Do not immediately send IAQ measure. */
    sgp30_wait_ms(10);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SGP30 humidity command failed: %s (0x%x)", esp_err_to_name(err), (unsigned)err);
    }
}

static bool sgp30_measure(uint16_t *co2, uint16_t *tvoc)
{
    esp_err_t err = sgp30_cmd(0x20, 0x08);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SGP30 measure command failed: %s (0x%x)", esp_err_to_name(err), (unsigned)err);
        return false;
    }
    int64_t command_done_us = esp_timer_get_time();
    sgp30_wait_ms(12); /* Maximum execution time, guaranteed across tick phase. */
    uint8_t rx[6] = {0};
    int64_t waited_us = esp_timer_get_time() - command_done_us;
    err = i2c_master_read_from_device(I2C_PORT, SGP30_ADDR, rx, sizeof(rx), pdMS_TO_TICKS(100));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SGP30 result read failed: %s (0x%x), waited=%lldus",
                 esp_err_to_name(err), (unsigned)err, (long long)waited_us);
        return false;
    }
    if (sgp30_crc8(rx, 2) != rx[2] || sgp30_crc8(rx + 3, 2) != rx[5]) {
        ESP_LOGW(TAG, "SGP30 result CRC failed: %02x %02x %02x %02x %02x %02x",
                 rx[0], rx[1], rx[2], rx[3], rx[4], rx[5]);
        return false;
    }
    *co2 = ((uint16_t)rx[0] << 8) | rx[1];
    *tvoc = ((uint16_t)rx[3] << 8) | rx[4];
    if (*co2 < 400 || *co2 > 60000) {
        ESP_LOGW(TAG, "SGP30 eCO2 output out of range: %u (TVOC=%u)", (unsigned)*co2, (unsigned)*tvoc);
        return false;
    }
    return true;
}

static int mq2_read_avg(void)
{
    int sum = 0;
    for (int i = 0; i < 16; i++) {
        int raw = adc1_get_raw(MQ2_ADC_CHANNEL);
        if (raw < 0 || raw > 4095) return -1;
        sum += raw;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return sum / 16;
}

typedef enum {
    DHT_OK = 0,
    DHT_ERR_RESP_LOW,
    DHT_ERR_RESP_HIGH,
    DHT_ERR_BIT_LOW,
    DHT_ERR_BIT_HIGH,
    DHT_ERR_CHECKSUM,
    DHT_ERR_RANGE,
} dht_status_t;

static const char *dht_status_name(dht_status_t st)
{
    switch (st) {
    case DHT_OK: return "ok";
    case DHT_ERR_RESP_LOW: return "no response low";
    case DHT_ERR_RESP_HIGH: return "no response high";
    case DHT_ERR_BIT_LOW: return "bit low timeout";
    case DHT_ERR_BIT_HIGH: return "bit high timeout";
    case DHT_ERR_CHECKSUM: return "checksum";
    case DHT_ERR_RANGE: return "range";
    default: return "unknown";
    }
}

static bool dht_wait_while_level(int level, uint32_t timeout_us, uint32_t *elapsed_us)
{
    uint32_t t = 0;
    while (gpio_get_level(DHT_GPIO_PIN) == level) {
        if (t++ >= timeout_us) return false;
        ets_delay_us(1);
    }
    if (elapsed_us) *elapsed_us = t;
    return true;
}

static dht_status_t dht_read_auto(float *temperature, float *humidity)
{
    uint8_t data[5] = {0};

    gpio_set_pull_mode(DHT_GPIO_PIN, GPIO_PULLUP_ONLY);
    gpio_set_direction(DHT_GPIO_PIN, GPIO_MODE_OUTPUT_OD);
    gpio_set_level(DHT_GPIO_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(DHT_GPIO_PIN, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(DHT_GPIO_PIN, 1);
    ets_delay_us(40);
    gpio_set_direction(DHT_GPIO_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(DHT_GPIO_PIN, GPIO_PULLUP_ONLY);

    taskENTER_CRITICAL(&s_dht_mux);

    /* Sensor response: ~80us low, then ~80us high. The first wait handles
       either an already-low line or a short remaining idle-high period. */
    if (!dht_wait_while_level(1, 120, NULL)) {
        taskEXIT_CRITICAL(&s_dht_mux);
        return DHT_ERR_RESP_LOW;
    }
    if (!dht_wait_while_level(0, 120, NULL)) {
        taskEXIT_CRITICAL(&s_dht_mux);
        return DHT_ERR_RESP_HIGH;
    }
    if (!dht_wait_while_level(1, 120, NULL)) {
        taskEXIT_CRITICAL(&s_dht_mux);
        return DHT_ERR_RESP_HIGH;
    }

    for (int i = 0; i < 40; i++) {
        uint32_t high_us = 0;
        if (!dht_wait_while_level(0, 100, NULL)) {
            taskEXIT_CRITICAL(&s_dht_mux);
            return DHT_ERR_BIT_LOW;
        }
        if (!dht_wait_while_level(1, 120, &high_us)) {
            taskEXIT_CRITICAL(&s_dht_mux);
            return DHT_ERR_BIT_HIGH;
        }
        data[i / 8] <<= 1;
        if (high_us > 45) data[i / 8] |= 1;
    }

    taskEXIT_CRITICAL(&s_dht_mux);

    uint8_t sum = (uint8_t)(data[0] + data[1] + data[2] + data[3]);
    if (sum != data[4]) return DHT_ERR_CHECKSUM;

    float h = 0.0f;
    float t = 0.0f;

    if (data[1] == 0 && data[3] == 0) {
        /* DHT11 format: integer humidity and temperature. */
        h = (float)data[0];
        t = (float)data[2];
    } else {
        /* DHT22/AM2302 format: 16-bit fixed point. */
        uint16_t raw_h = ((uint16_t)data[0] << 8) | data[1];
        uint16_t raw_t = ((uint16_t)(data[2] & 0x7f) << 8) | data[3];
        h = raw_h / 10.0f;
        t = raw_t / 10.0f;
        if (data[2] & 0x80) t = -t;
    }

    if (t < -20.0f || t > 80.0f || h < 0.0f || h > 100.0f) return DHT_ERR_RANGE;
    *temperature = t;
    *humidity = h;
    return DHT_OK;
}

static void actuators_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << BUZZER_GPIO) | (1ULL << FAN_DIR_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_level(BUZZER_GPIO, 1);
    gpio_set_level(FAN_DIR_GPIO, 0);

    ledc_timer_config_t servo_timer = {
        .speed_mode = SERVO_LEDC_MODE,
        .duty_resolution = SERVO_LEDC_RES,
        .timer_num = SERVO_LEDC_TIMER,
        .freq_hz = SERVO_LEDC_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&servo_timer));
    ledc_channel_config_t servo_ch = {
        .gpio_num = SERVO_GPIO,
        .speed_mode = SERVO_LEDC_MODE,
        .channel = SERVO_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = SERVO_LEDC_TIMER,
        .duty = SERVO_US_TO_DUTY(SERVO_LOCKED_US),
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&servo_ch));

    ledc_timer_config_t fan_timer = {
        .speed_mode = FAN_LEDC_MODE,
        .duty_resolution = FAN_LEDC_RES,
        .timer_num = FAN_LEDC_TIMER,
        .freq_hz = FAN_LEDC_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&fan_timer));
    ledc_channel_config_t fan_ch = {
        .gpio_num = FAN_PWM_GPIO,
        .speed_mode = FAN_LEDC_MODE,
        .channel = FAN_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = FAN_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&fan_ch));
}

static void set_buzzer(bool on)
{
    gpio_set_level(BUZZER_GPIO, on ? 0 : 1);
}

static void set_door(bool open)
{
    ledc_set_duty(SERVO_LEDC_MODE, SERVO_LEDC_CHANNEL,
                  SERVO_US_TO_DUTY(open ? SERVO_OPEN_US : SERVO_LOCKED_US));
    ledc_update_duty(SERVO_LEDC_MODE, SERVO_LEDC_CHANNEL);
}

static void set_fan(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    gpio_set_level(FAN_DIR_GPIO, pct > 0 ? 1 : 0);

    /* Some 5V brushless fans need a short high-duty kick even when the final
     * command is not low.  For a 100% command this is still effectively full
     * speed, but it makes startup behaviour deterministic. */
    if (pct > 0) {
        ledc_set_duty(FAN_LEDC_MODE, FAN_LEDC_CHANNEL, FAN_DUTY_MAX);
        ledc_update_duty(FAN_LEDC_MODE, FAN_LEDC_CHANNEL);
        vTaskDelay(pdMS_TO_TICKS(FAN_START_BOOST_MS));
    }

    uint32_t duty = fan_pct_to_duty(pct);
    ledc_set_duty(FAN_LEDC_MODE, FAN_LEDC_CHANNEL, duty);
    ledc_update_duty(FAN_LEDC_MODE, FAN_LEDC_CHANNEL);
}

static bool uart_send_line(const char *line, size_t length)
{
    if (!line || !length || !s_uart_tx_lock ||
        xSemaphoreTake(s_uart_tx_lock, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    int written = uart_write_bytes(UART_P4_NUM, line, length);
    xSemaphoreGive(s_uart_tx_lock);
    if (written != (int)length) ESP_LOGW(TAG, "UART short write %d/%u", written, (unsigned)length);
    return written == (int)length;
}

static void handle_cmd_line(const char *line)
{
    sensor_command_t command;
    if (!sensor_protocol_parse_command(line, &command)) {
        ESP_LOGW(TAG, "Invalid UART command rejected");
        return;
    }
    switch (command.kind) {
    case S3_CMD_PING: {
        char reply[32];
        int length = snprintf(reply, sizeof(reply), "PONG:%lu\r\n", (unsigned long)command.value);
        bool queued = length > 0 && length < (int)sizeof(reply) && uart_send_line(reply, (size_t)length);
        ESP_LOGI(TAG, "RX PING=%lu; PONG queued=%d (P4 receipt still required)",
                 (unsigned long)command.value, queued);
        break;
    }
    case S3_CMD_BUZZER:
        set_buzzer(command.value != 0);
        ESP_LOGI(TAG, "RX buzzer command=%lu", (unsigned long)command.value);
        break;
    case S3_CMD_DOOR:
        set_door(command.value != 0);
        ESP_LOGI(TAG, "RX door command=%lu", (unsigned long)command.value);
        break;
    case S3_CMD_FAN:
        set_fan((int)command.value);
        ESP_LOGI(TAG, "RX fan command=%lu", (unsigned long)command.value);
        break;
    default:
        break;
    }
}

static void uart_cmd_task(void *arg)
{
    (void)arg;
    char line[96];
    size_t pos = 0;
    bool dropping = false;
    uint8_t ch;
    while (1) {
        int n = uart_read_bytes(UART_P4_NUM, &ch, 1, pdMS_TO_TICKS(100));
        if (n <= 0) continue;
        if (ch == '\n' || ch == '\r') {
            if (!dropping && pos) {
                line[pos] = 0;
                handle_cmd_line(line);
            }
            pos = 0;
            dropping = false;
        } else if (dropping) {
            continue;
        } else if (ch >= 0x20 && ch <= 0x7e && pos < sizeof(line) - 1) {
            line[pos++] = (char)ch;
        } else {
            /* Never execute a command-shaped suffix of a damaged long line. */
            pos = 0;
            dropping = true;
        }
    }
}

static bool publish_frame(const sensor_frame_t *f)
{
    char json[320];
    sensor_wire_frame_t wire = {
        .seq=f->seq, .uptime_ms=f->uptime_ms, .quality_flags=f->quality_flags,
        .warmup_pct=f->warmup_pct, .temperature=f->temperature, .humidity=f->humidity,
        .smoke_raw=f->mq2_ok ? (uint16_t)f->mq2_value : 0,
        .eco2_ppm=f->co2, .tvoc_ppb=f->tvoc,
    };
    size_t length = sensor_protocol_format(json, sizeof(json), &wire);
    if (!length) {
        ESP_LOGE(TAG, "Sensor frame formatting failed; nothing sent");
        return false;
    }
    return uart_send_line(json, length);
}

static uint8_t percent_ready(uint64_t elapsed_ms, uint32_t settling_seconds)
{
    uint64_t total_ms = (uint64_t)settling_seconds * 1000;
    return elapsed_ms >= total_ms ? 100 : (uint8_t)(elapsed_ms * 100 / total_ms);
}

static void sensor_task(void *arg)
{
    (void)arg;
    bool sgp_present = sgp30_init();
    int64_t sgp_initialized_ms = esp_timer_get_time() / 1000;
    int64_t next_sgp_retry_ms = sgp_initialized_ms + 10000;
    unsigned sgp_failures = 0;
    uint32_t seq = 0, cycle = 0;
    TickType_t wake = xTaskGetTickCount();

    while (1) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        if (!sgp_present && now_ms >= next_sgp_retry_ms) {
            sgp_present = sgp30_init();
            sgp_initialized_ms = esp_timer_get_time() / 1000;
            next_sgp_retry_ms = sgp_initialized_ms + 10000;
            sgp_failures = 0;
        }
        sensor_frame_t prev = {0};
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
            prev = s_last;
            xSemaphoreGive(s_lock);
        }
        if (sgp_present && prev.dht_ok) {
            sgp30_set_humidity_compensation(prev.temperature, prev.humidity);
        }
        uint16_t co2 = 0, tvoc = 0;
        bool sgp_ok = sgp_present && sgp30_measure(&co2, &tvoc);
        if (sgp_ok) sgp_failures = 0;
        else if (sgp_present && ++sgp_failures >= 3) {
            sgp_present = false;
            next_sgp_retry_ms = now_ms + 10000;
            ESP_LOGW(TAG, "SGP30 three consecutive failures; retry IAQ initialization in 10s");
        }

        /* SGP30 runs at 1 Hz even while UART publishing and DHT sampling remain
         * at 2 s. No network or host command is needed to keep it measuring. */
        if ((cycle++ % (PUBLISH_INTERVAL_MS / SENSOR_LOOP_MS)) == 0) {
            sensor_frame_t f = {0};
            float t = 0.0f, h = 0.0f;
            dht_status_t dht_status = dht_read_auto(&t, &h);
            f.dht_ok = dht_status == DHT_OK;
            if (f.dht_ok) {
                f.raw_temperature=t; f.raw_humidity=h;
                f.temperature=t + DHT_TEMP_OFFSET_C; f.humidity=h;
                /* A large real rise is safety-relevant. Log it, but never
                 * substitute yesterday's lower temperature as a fresh sample. */
                if (prev.dht_ok && fabsf(f.temperature-prev.temperature)>DHT_MAX_STEP_C)
                    ESP_LOGW(TAG, "Large measured temperature change: %.1f -> %.1f",
                             (double)prev.temperature, (double)f.temperature);
            }
            f.mq2_value=mq2_read_avg();
            f.mq2_ok=f.mq2_value>=0 && f.mq2_value<=4095;
            f.sgp_ok=sgp_ok;
            if (sgp_ok) {f.co2=co2;f.tvoc=tvoc;}
            int64_t captured_ms=esp_timer_get_time()/1000;
            uint8_t mq_ready=percent_ready((uint64_t)captured_ms,MQ2_WARMUP_S);
            uint8_t sgp_ready=sgp_present ? percent_ready((uint64_t)(captured_ms-sgp_initialized_ms),GAS_STABLE_S) : 0;
            f.warmup_pct=mq_ready<sgp_ready ? mq_ready : sgp_ready;
            f.gas_stable=mq_ready==100 && sgp_ready==100;
            if (!f.dht_ok) f.quality_flags|=S3_QUALITY_DHT_FAILED;
            if (!f.mq2_ok) f.quality_flags|=S3_QUALITY_MQ_ADC_FAILED;
            if (!f.sgp_ok) f.quality_flags|=S3_QUALITY_SGP_FAILED;
            if (mq_ready<100) f.quality_flags|=S3_QUALITY_MQ_WARMUP;
            if (sgp_ready<100) f.quality_flags|=S3_QUALITY_SGP_WARMUP;
            f.seq=++seq;
            f.uptime_ms=(uint32_t)captured_ms;
            if (xSemaphoreTake(s_lock,pdMS_TO_TICKS(50))==pdTRUE) {
                s_last=f;
                xSemaphoreGive(s_lock);
            }
            bool sent=publish_frame(&f); /* Metadata is sent even if all sensors failed. */
            ESP_LOGI(TAG,"UART queued=%d seq=%lu uptime_ms=%lu flags=0x%lx warmup=%u%% dht=%s mq_adc=%d sgp=%d",
                     sent,(unsigned long)f.seq,(unsigned long)f.uptime_ms,
                     (unsigned long)f.quality_flags,f.warmup_pct,
                     dht_status_name(dht_status),f.mq2_ok,f.sgp_ok);
        }
        vTaskDelayUntil(&wake,pdMS_TO_TICKS(SENSOR_LOOP_MS));
    }
}


void app_main(void)
{
    ESP_LOGI(TAG, "LabGuardian S3 sensor node: UART-only sensor and actuator bridge");
    ESP_LOGI(TAG, "SGP30 timing fix: tick_hz=%u init/humidity>=10ms measure>=12ms, CRC checked",
             (unsigned)configTICK_RATE_HZ);
    s_lock = xSemaphoreCreateMutex();
    s_uart_tx_lock = xSemaphoreCreateMutex();
    if (!s_lock || !s_uart_tx_lock) { ESP_LOGE(TAG, "Mutex allocation failed"); return; }

    uart_p4_init();
    i2c_init();
    adc1_config_width(ADC_WIDTH_BIT_12);
    adc1_config_channel_atten(MQ2_ADC_CHANNEL, ADC_ATTEN_DB_11);
    actuators_init();
    set_buzzer(false);
    set_door(false);
    set_fan(0);

    if (xTaskCreate(sensor_task, "sensor_task", 4096, NULL, 5, NULL) != pdPASS)
        ESP_LOGE(TAG, "Sensor task creation failed");
    if (xTaskCreate(uart_cmd_task, "uart_cmd", 3072, NULL, 6, NULL) != pdPASS)
        ESP_LOGE(TAG, "UART command task creation failed");
}
