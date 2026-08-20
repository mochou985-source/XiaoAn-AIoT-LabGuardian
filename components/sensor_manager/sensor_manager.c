/* ================================================================
 * sensor_manager.c — 环境传感器采集实现
 * ----------------------------------------------------------------
 * 数据流：
 *   sensor_task(2 s 周期)
 *     ├─► sensor_manager_update()
 *     │     ├─► dht22_read()         温湿度
 *     │     ├─► sgp30_measure()      CO₂ / TVOC
 *     │     └─► gpio_get_level()     门磁
 *     └─► sensor_manager_get_data()  其它任务读取快照
 * 注：MQ-2 烟雾 ADC 在 S3 传感器节点上，smoke_raw 由 UART3 注入。
 * ================================================================ */

#include "sensor_manager.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "SensorMgr";

/* 模块内部状态（s_data 由 s_mutex 保护） */
static sensor_data_t             s_data;
static SemaphoreHandle_t         s_mutex;
static i2c_master_bus_handle_t   s_i2c_bus;
static i2c_master_dev_handle_t   s_sgp30;

/* ──────────────────────────────────────────────────────────────────
 * dht22_read — 读取 DHT22 单总线温湿度
 * 当前为占位实现，返回固定值；正式实现需要 RMT 外设产生精确时序。
 * ────────────────────────────────────────────────────────────────── */
static esp_err_t dht22_read(float *temp, float *hum)
{
    *temp = 25.5f;
    *hum  = 60.0f;
    return ESP_OK;
}

/* ──────────────────────────────────────────────────────────────────
 * sgp30_measure — 通过 I2C 读取 SGP30 的 CO₂ 与 TVOC
 * 指令 0x2008 (measure_air_quality)，量测耗时 ≥12 ms。
 * rx[0..1] = CO₂ ppm，rx[2] CRC，rx[3..4] = TVOC ppb，rx[5] CRC。
 * ────────────────────────────────────────────────────────────────── */
static esp_err_t sgp30_measure(uint16_t *co2, uint16_t *tvoc)
{
    const uint8_t cmd[2] = {0x20, 0x08};
    uint8_t       rx[6]  = {0};

    esp_err_t ret = i2c_master_transmit(s_sgp30, cmd, sizeof(cmd), pdMS_TO_TICKS(50));
    if (ret != ESP_OK) return ret;

    vTaskDelay(pdMS_TO_TICKS(12));

    ret = i2c_master_receive(s_sgp30, rx, sizeof(rx), pdMS_TO_TICKS(50));
    if (ret != ESP_OK) return ret;

    *co2  = ((uint16_t)rx[0] << 8) | rx[1];   /* 忽略 CRC rx[2] */
    *tvoc = ((uint16_t)rx[3] << 8) | rx[4];
    return ESP_OK;
}

/* ──────────────────────────────────────────────────────────────────
 * door_isr — 门磁状态变化中断（保留接口，主轮询读取）
 * ────────────────────────────────────────────────────────────────── */
static void IRAM_ATTR door_isr(void *arg) { }

/* ──────────────────────────────────────────────────────────────────
 * sensor_manager_init — 初始化所有传感器外设
 *   1) 创建互斥
 *   2) 配置门磁 GPIO + ISR
 *   3) 创建 I2C 主机总线 + 添加 SGP30 设备 + 触发 init_air_quality
 * ────────────────────────────────────────────────────────────────── */
esp_err_t sensor_manager_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    memset(&s_data, 0, sizeof(s_data));

    /* 门磁：输入 + 上拉 + 任意边沿中断 */
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << CFG_SENSOR_DOOR_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_ANYEDGE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    esp_err_t isr_ret = gpio_install_isr_service(0);
    if (isr_ret != ESP_OK && isr_ret != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(isr_ret);
    }
    ESP_ERROR_CHECK(gpio_isr_handler_add(CFG_SENSOR_DOOR_GPIO, door_isr, NULL));

    /* I2C：SGP30 7-bit 地址 0x58，100 kHz 标速 */
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port             = I2C_NUM_0,
        .sda_io_num           = CFG_SENSOR_SGP30_SDA_GPIO,
        .scl_io_num           = CFG_SENSOR_SGP30_SCL_GPIO,
        .clk_source           = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt    = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &s_i2c_bus));

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = 0x58,
        .scl_speed_hz    = 100000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_sgp30));

    /* SGP30 init_air_quality（指令 0x2003，建立内部基线） */
    const uint8_t init_cmd[2] = {0x20, 0x03};
    i2c_master_transmit(s_sgp30, init_cmd, sizeof(init_cmd), pdMS_TO_TICKS(50));
    vTaskDelay(pdMS_TO_TICKS(10));

    ESP_LOGI(TAG, "Sensor manager initialized");
    return ESP_OK;
}

/* ──────────────────────────────────────────────────────────────────
 * sensor_manager_update — 一次完整采样并刷新内部快照
 * smoke_raw 由 S3 UART3 节点注入，此处不读 ADC。
 * ────────────────────────────────────────────────────────────────── */
void sensor_manager_update(void)
{
    sensor_data_t tmp = {0};
    float t = 0, h = 0;
    uint16_t co2 = 400, tvoc = 0;

    if (dht22_read(&t, &h) == ESP_OK) {
        tmp.temperature = t;
        tmp.humidity    = h;
    } else {
        ESP_LOGW(TAG, "DHT22 read failed");
    }

    if (sgp30_measure(&co2, &tvoc) == ESP_OK) {
        tmp.co2_ppm  = co2;
        tmp.tvoc_ppb = tvoc;
    } else {
        ESP_LOGW(TAG, "SGP30 read failed");
    }

    /* smoke_raw 保持上次值（由 uart_sensor 回调通过 process_sensor_data 写入） */
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        tmp.smoke_raw = s_data.smoke_raw;
        xSemaphoreGive(s_mutex);
    }

    /* 门磁低电平 = 开门（接 GND） */
    tmp.door_open    = (gpio_get_level(CFG_SENSOR_DOOR_GPIO) == 0);
    tmp.gas_alarm    = (co2   > CFG_ALARM_CO2_PPM)  || (tvoc > CFG_ALARM_TVOC_PPB);
    tmp.smoke_alarm  = (tmp.smoke_raw > CFG_ALARM_SMOKE_RAW);
    tmp.temp_alarm   = (t     > CFG_ALARM_TEMP_HIGH_C);
    tmp.timestamp_ms = esp_timer_get_time() / 1000;

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        memcpy(&s_data, &tmp, sizeof(sensor_data_t));
        xSemaphoreGive(s_mutex);
    }

    ESP_LOGD(TAG, "T=%.1f H=%.1f CO2=%u TVOC=%u Smoke=%u Door=%d",
             t, h, co2, tvoc, tmp.smoke_raw, tmp.door_open);
}

/* ──────────────────────────────────────────────────────────────────
 * sensor_manager_get_data — 拷贝最新快照（线程安全）
 * ────────────────────────────────────────────────────────────────── */
void sensor_manager_get_data(sensor_data_t *out)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        memcpy(out, &s_data, sizeof(sensor_data_t));
        xSemaphoreGive(s_mutex);
    }
}

/* ──────────────────────────────────────────────────────────────────
 * sensor_manager_is_alarm — 是否任一报警标志被置位
 * ────────────────────────────────────────────────────────────────── */
bool sensor_manager_is_alarm(void)
{
    return s_data.gas_alarm || s_data.smoke_alarm || s_data.temp_alarm;
}
