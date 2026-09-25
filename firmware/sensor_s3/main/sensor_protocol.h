#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    S3_QUALITY_DHT_FAILED=1U, S3_QUALITY_MQ_ADC_FAILED=2U,
    S3_QUALITY_SGP_FAILED=4U, S3_QUALITY_MQ_WARMUP=8U,
    S3_QUALITY_SGP_WARMUP=16U
};
typedef struct {
    uint32_t seq, uptime_ms, quality_flags;
    uint8_t warmup_pct;
    float temperature, humidity;
    uint16_t smoke_raw, eco2_ppm, tvoc_ppb;
} sensor_wire_frame_t;
/* Flat numeric JSON plus CRLF, with unusable sensor fields omitted. A frame
 * containing metadata only is still a live link, not valid sensor evidence. */
size_t sensor_protocol_format(char *out,size_t capacity,const sensor_wire_frame_t *frame);

typedef enum { S3_CMD_NONE=0,S3_CMD_PING,S3_CMD_BUZZER,S3_CMD_DOOR,S3_CMD_FAN } sensor_command_kind_t;
typedef struct {sensor_command_kind_t kind;uint32_t value;} sensor_command_t;
bool sensor_protocol_parse_command(const char *line,sensor_command_t *command);
