#pragma once
#include "guardian_core.h"
#include "sensor_manager.h"
#include "esp_err.h"
esp_err_t guardian_monitor_init(void);
void guardian_monitor_ingest(sensor_data_t *sample);
bool guardian_monitor_tick(void); /* true for a new alarm, not each heartbeat */
void guardian_monitor_get(guardian_core_t *out);
void guardian_monitor_acknowledge(void);
/* Confirm only the same events the operator saw before an action was queued. */
void guardian_monitor_acknowledge_snapshot(const uint32_t sequences[4]);
bool guardian_monitor_reset(void);
char *guardian_monitor_json(const char *node_id); /* caller free() */
