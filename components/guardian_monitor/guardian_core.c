#include "guardian_core.h"
#include <math.h>
#include <string.h>

static const uint8_t bits[4] = { GUARD_TEMP, GUARD_SMOKE, GUARD_ECO2, GUARD_TVOC };
static float reading(const guardian_core_t *g, int i) {
    return i == 0 ? g->sample.temperature : i == 1 ? g->sample.smoke_raw :
           i == 2 ? g->sample.eco2_ppm : g->sample.tvoc_ppb;
}
static float limit(const guardian_core_t *g, int i) {
    return i == 0 ? g->config.temp_limit : i == 1 ? g->config.smoke_limit :
           i == 2 ? g->config.eco2_limit : g->config.tvoc_limit;
}
void guardian_core_init(guardian_core_t *g, const guard_config_t *config) {
    memset(g, 0, sizeof(*g));
    g->config = *config;
    for (int i=0; i<4; ++i) g->events[i].normal_since_ms = -1;
}
bool guardian_core_accept(guardian_core_t *g, const guard_sample_t *s) {
    if (!s || (s->mask & ~GUARD_ALL) || s->received_ms < 0) return false;
    if ((s->mask & GUARD_TEMP) && (!isfinite(s->temperature) || s->temperature < -40 || s->temperature > 125)) return false;
    if ((s->mask & GUARD_HUM) && (!isfinite(s->humidity) || s->humidity < 0 || s->humidity > 100)) return false;
    if ((s->mask & GUARD_SMOKE) && s->smoke_raw > 4095) return false;
    if (g->seen && s->received_ms <= g->sample.received_ms) return false;
    guardian_core_tick(g, s->received_ms); /* invalidate recovery across gaps */
    g->sample = *s; /* never merge absent values from previous packets */
    g->seen = true;
    ++g->sample_count;
    guardian_core_tick(g, s->received_ms);
    return true;
}
void guardian_core_tick(guardian_core_t *g, int64_t now_ms) {
    bool fresh = g->seen && now_ms >= g->sample.received_ms &&
                 now_ms - g->sample.received_ms <= g->config.stale_ms;
    bool usable = fresh && g->sample.quality_ok;
    g->quality = !g->seen ? GUARD_MISSING : !fresh ? GUARD_STALE :
        (!usable || g->sample.mask != GUARD_ALL) ? GUARD_PARTIAL : GUARD_VALID;
    g->status = g->quality == GUARD_VALID ? GUARD_NORMAL : GUARD_UNKNOWN;
    g->pending = 0;
    for (int i=0; i<4; ++i) {
        guard_event_t *event = &g->events[i];
        bool available = usable && (g->sample.mask & bits[i]);
        bool high = available && reading(g,i) >= limit(g,i);
        /* Critical readings are evaluated on each usable field even in a
         * partial packet. Missing another sensor never suppresses an alarm. */
        if (high) {
            if (!event->latched) {
                event->sequence = ++g->next_sequence;
                event->created_ms = now_ms;
                event->acknowledged = false;
            }
            event->latched = true;
            event->recovered = false;
            event->normal_since_ms = -1;
        } else if (event->latched) {
            /* Hysteresis + continuously fresh evidence. A lost sensor is not
             * recovery, and ACK never clears a physical-risk latch. */
            if (available && reading(g,i) < limit(g,i) * 0.9f) {
                if (event->normal_since_ms < 0) event->normal_since_ms = now_ms;
                event->recovered = now_ms - event->normal_since_ms >= g->config.recovery_ms;
            } else {
                event->normal_since_ms = -1;
                event->recovered = false;
            }
        }
        if (event->latched) {
            ++g->pending;
            guard_status_t status = i <= 1 ? GUARD_DANGER : GUARD_WARNING;
            if (status > g->status) g->status = status;
        }
    }
}
void guardian_core_acknowledge(guardian_core_t *g) {
    for (int i=0; i<4; ++i) if (g->events[i].latched) g->events[i].acknowledged = true;
}
bool guardian_core_reset(guardian_core_t *g) {
    if (g->quality != GUARD_VALID) return false;
    for (int i=0; i<4; ++i) {
        guard_event_t *event = &g->events[i];
        if (event->latched && (!event->acknowledged || !event->recovered)) return false;
    }
    for (int i=0; i<4; ++i) {
        g->events[i].latched = false;
        g->events[i].normal_since_ms = -1;
    }
    g->pending = 0;
    g->status = GUARD_NORMAL;
    return true;
}
const char *guardian_status_name(guard_status_t value) {
    static const char *names[] = { "unknown", "normal", "warning", "danger" };
    return value <= GUARD_DANGER ? names[value] : "unknown";
}
const char *guardian_quality_name(guard_quality_t value) {
    static const char *names[] = { "missing", "stale", "partial", "valid" };
    return value <= GUARD_VALID ? names[value] : "missing";
}
