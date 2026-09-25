#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Portable safety policy: no network, heap allocation or model calls. */
enum { GUARD_TEMP=1, GUARD_HUM=2, GUARD_SMOKE=4, GUARD_ECO2=8, GUARD_TVOC=16, GUARD_ALL=31 };
typedef enum { GUARD_UNKNOWN, GUARD_NORMAL, GUARD_WARNING, GUARD_DANGER } guard_status_t;
typedef enum { GUARD_MISSING, GUARD_STALE, GUARD_PARTIAL, GUARD_VALID } guard_quality_t;
typedef struct {
    float temperature, humidity;
    uint16_t smoke_raw, eco2_ppm, tvoc_ppb;
    uint8_t mask;
    bool quality_ok;
    int64_t received_ms;
    /* Metadata belongs to the same accepted sample; never borrow it from a
     * newer transport packet which safety policy rejected as a duplicate. */
    uint32_t source_sequence, source_quality_flags;
    uint8_t source_warmup_pct;
    bool source_sequence_valid, source_quality_valid, source_warmup_valid;
} guard_sample_t;
typedef struct {
    float temp_limit;
    uint16_t smoke_limit, eco2_limit, tvoc_limit;
    uint32_t stale_ms, recovery_ms;
} guard_config_t;
typedef struct {
    uint32_t sequence;
    bool latched, acknowledged, recovered;
    int64_t created_ms, normal_since_ms;
} guard_event_t;
typedef struct {
    guard_config_t config;
    guard_sample_t sample;
    bool seen;
    uint32_t sample_count;
    guard_status_t status;
    guard_quality_t quality;
    guard_event_t events[4]; /* temperature, raw smoke, equivalent CO2, TVOC */
    uint32_t next_sequence;
    int pending;
} guardian_core_t;
void guardian_core_init(guardian_core_t *g, const guard_config_t *config);
bool guardian_core_accept(guardian_core_t *g, const guard_sample_t *sample);
void guardian_core_tick(guardian_core_t *g, int64_t now_ms);
void guardian_core_acknowledge(guardian_core_t *g);
bool guardian_core_reset(guardian_core_t *g); /* only after valid recovery + acknowledgement */
const char *guardian_status_name(guard_status_t value);
const char *guardian_quality_name(guard_quality_t value);
