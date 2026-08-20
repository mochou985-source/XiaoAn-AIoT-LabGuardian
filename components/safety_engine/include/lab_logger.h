#pragma once

/* ================================================================
 * lab_logger — 断网期间安全事件缓冲（NVS 持久化）
 * ----------------------------------------------------------------
 * 仅在断网时写入。联网后 lab_logger_flush() 批量补发到手机。
 * 与日报无关，日报使用 RAM 计数器。
 * ================================================================ */

#include <stdint.h>
#include <stdbool.h>

#define LAB_LOG_MAX 30

typedef enum {
    LOG_SENSOR_ALARM = 0,
    LOG_SCENE_CHANGE,
    LOG_FSM_ACTION,
    LOG_VLM_PATROL,
    LOG_ACCESS,
} log_event_type_t;

typedef struct {
    int64_t          ts_sec;    /* unix时间戳，SNTP未同步时为0 */
    int64_t          boot_ms;   /* 启动后毫秒，始终有效 */
    log_event_type_t type;
    char             content[88];
} log_event_t;

void lab_logger_init(void);

/* 仅在断网时调用 */
void lab_logger_write(log_event_type_t type, const char *content);

/* 只写入 microSD 证据链，不进入等待手机补发的 NVS ring。 */
void lab_logger_write_local(log_event_type_t type, const char *content);

/* 联网后调用：把所有缓存条目推送到手机，然后清空 */
void lab_logger_flush(void);
