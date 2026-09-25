#pragma once

/* ================================================================
 * sensor_manager — 环境传感器统一管理
 * ----------------------------------------------------------------
 * 职责：
 *   1. 周期性采集 DHT22（温湿度）、SGP30（CO₂/TVOC）、MQ-2（烟雾）
 *      及门磁开关状态。
 *   2. 维护一份线程安全的传感器数据快照（sensor_data_t）。
 *   3. 在采样时根据阈值自动设置 gas/smoke/temp 报警标志，供
 *      decision_engine 与 ui_manager 消费。
 *
 * 引脚 / 阈值 全部在 project_config.h 中集中管理。
 * ================================================================ */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "project_config.h"

typedef enum {
    SENSOR_SOURCE_UNKNOWN = 0,
    SENSOR_SOURCE_UART_S3,
    SENSOR_SOURCE_MQTT,
} sensor_source_t;

enum {
    SENSOR_PAYLOAD_TEMP  = 1U << 0,
    SENSOR_PAYLOAD_HUM   = 1U << 1,
    SENSOR_PAYLOAD_SMOKE = 1U << 2,
    SENSOR_PAYLOAD_CO2   = 1U << 3,
    SENSOR_PAYLOAD_TVOC  = 1U << 4,
    SENSOR_PAYLOAD_ENV_ALL = SENSOR_PAYLOAD_TEMP | SENSOR_PAYLOAD_HUM |
                             SENSOR_PAYLOAD_SMOKE | SENSOR_PAYLOAD_CO2 |
                             SENSOR_PAYLOAD_TVOC,
};

/* S3 protocol quality flags: bad/unready channels are omitted, never zero-filled. */
enum {
    SENSOR_QUALITY_DHT_INVALID=1U, SENSOR_QUALITY_MQ_INVALID=2U,
    SENSOR_QUALITY_SGP_INVALID=4U, SENSOR_QUALITY_MQ_WARMUP=8U,
    SENSOR_QUALITY_SGP_WARMUP=16U, SENSOR_QUALITY_KNOWN=31U,
};

/* 传感器数据快照（跨任务共享，由内部互斥保护） */
typedef struct {
    float    temperature;    /* 温度 °C            */
    float    humidity;       /* 相对湿度 %RH       */
    uint16_t co2_ppm;        /* CO₂ 浓度 ppm       */
    uint16_t tvoc_ppb;       /* TVOC 浓度 ppb      */
    uint16_t smoke_raw;      /* MQ-2 ADC 原始值    */
    bool     door_open;      /* 门磁状态：true=开  */
    bool     gas_alarm;      /* CO₂ / TVOC 超阈值  */
    bool     smoke_alarm;    /* 烟雾超阈值         */
    bool     temp_alarm;     /* 温度超阈值         */
    /* P4 receives frames from S3 and MQTT nodes with independent clocks. */
    int64_t  timestamp_ms;   /* P4 receipt time, monotonic ms since P4 boot */
    sensor_source_t source;  /* transport which delivered this sample */
    uint8_t  payload_mask;   /* which environment fields were present */

    /* Optional metadata supplied by the S3 UART protocol.  These are never
     * synthesized by P4: the valid bits stay false for legacy S3 frames. */
    uint32_t source_uptime_ms;
    uint32_t source_sequence;
    uint32_t source_quality_flags;
    uint8_t  source_warmup_pct;
    bool     source_uptime_valid;
    bool     source_sequence_valid;
    bool     source_quality_valid;
    bool     source_warmup_valid;
} sensor_data_t;

/* 初始化：配置 GPIO/ADC/I2C 总线，启动 SGP30 内部基线 */
esp_err_t sensor_manager_init(void);

/* 执行一次采样，更新内部快照（由 sensor_task 周期调用） */
void      sensor_manager_update(void);

/* 拷贝最新快照到 *out（线程安全） */
void      sensor_manager_get_data(sensor_data_t *out);

/* 是否当前任一报警标志位被置位 */
bool      sensor_manager_is_alarm(void);
