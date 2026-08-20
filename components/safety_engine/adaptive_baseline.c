/*
 * adaptive_baseline.c
 *
 * Robust online baseline for LabGuardian.
 * Design goals:
 * 1. Do not learn sensor warm-up drift as a normal baseline.
 * 2. Treat SGP30 eCO2/TVOC as weak auxiliary gas evidence, not as a true NDIR CO2 source.
 * 3. Require primary evidence before raising visible risk from baseline deviation.
 */

#include "adaptive_baseline.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "Baseline";

#define LEARNING_DURATION_US      90000000LL    /* 90 s */
#define LEARNING_MIN_SAMPLES      45
#define GAS_STABLE_DURATION_US   180000000LL    /* 180 s */

void baseline_metric_init(baseline_metric_t *b)
{
    if (!b) return;
    b->mean      = 0.0f;
    b->m2        = 0.0f;
    b->n         = 0;
    b->learned   = false;
    b->min_sigma = 0.0f;
}

void baseline_metric_update(baseline_metric_t *b, float value)
{
    if (!b || !isfinite(value)) return;
    b->n++;
    float delta = value - b->mean;
    b->mean += delta / (float)b->n;
    float delta2 = value - b->mean;
    b->m2 += delta * delta2;
}

float baseline_zscore(baseline_metric_t *b, float value)
{
    if (!b || b->n < 2 || !isfinite(value)) return 0.0f;

    float variance = b->m2 / (float)b->n;
    if (variance < 0.0f) variance = 0.0f;
    float stddev = sqrtf(variance);
    if (stddev < b->min_sigma) stddev = b->min_sigma;

    if (stddev < 0.001f) return 0.0f;
    return (value - b->mean) / stddev;
}

void adaptive_baseline_init(adaptive_baseline_t *ab)
{
    if (!ab) return;
    baseline_metric_init(&ab->temperature);
    baseline_metric_init(&ab->humidity);
    baseline_metric_init(&ab->co2);
    baseline_metric_init(&ab->tvoc);
    baseline_metric_init(&ab->smoke);

    ab->temperature.min_sigma = 1.5f;
    ab->humidity.min_sigma    = 5.0f;
    ab->co2.min_sigma         = 150.0f;
    ab->tvoc.min_sigma        = 60.0f;
    ab->smoke.min_sigma       = 60.0f;
    ab->start_time_us = esp_timer_get_time();

    ESP_LOGI(TAG, "Baseline init: learn=%ds samples>=%d gas_stable=%ds",
             (int)(LEARNING_DURATION_US / 1000000LL),
             LEARNING_MIN_SAMPLES,
             (int)(GAS_STABLE_DURATION_US / 1000000LL));
}

static bool sensor_sample_looks_valid(const sensor_data_t *s)
{
    if (!s) return false;
    if (!isfinite(s->temperature) || !isfinite(s->humidity)) return false;
    if (s->temperature < -20.0f || s->temperature > 80.0f) return false;
    if (s->humidity < 0.0f || s->humidity > 100.0f) return false;
    if (s->co2_ppm > 0 && s->co2_ppm < 400) return false;
    return true;
}

void adaptive_baseline_feed(adaptive_baseline_t *ab, const sensor_data_t *s)
{
    if (!ab || !sensor_sample_looks_valid(s)) return;

    baseline_metric_update(&ab->temperature, s->temperature);
    baseline_metric_update(&ab->humidity,    s->humidity);
    baseline_metric_update(&ab->smoke,       (float)s->smoke_raw);

    /* Learn gas channels only from plausible non-zero values. */
    if (s->co2_ppm >= 400) {
        baseline_metric_update(&ab->co2, (float)s->co2_ppm);
    }
    baseline_metric_update(&ab->tvoc, (float)s->tvoc_ppb);
}

bool adaptive_baseline_ready(adaptive_baseline_t *ab)
{
    if (!ab) return false;
    if (ab->temperature.learned) return true;

    int64_t elapsed = esp_timer_get_time() - ab->start_time_us;
    if (elapsed >= LEARNING_DURATION_US && ab->temperature.n >= LEARNING_MIN_SAMPLES) {
        ab->temperature.learned = true;
        ab->humidity.learned    = true;
        ab->co2.learned         = true;
        ab->tvoc.learned        = true;
        ab->smoke.learned       = true;

        ESP_LOGI(TAG, "Baseline ready: T=%.1f H=%.1f CO2=%.0f TVOC=%.0f Smoke=%.0f n=%d",
                 (double)ab->temperature.mean,
                 (double)ab->humidity.mean,
                 (double)ab->co2.mean,
                 (double)ab->tvoc.mean,
                 (double)ab->smoke.mean,
                 ab->temperature.n);
        return true;
    }
    return false;
}

void adaptive_baseline_get_progress(adaptive_baseline_t *ab,
                                    adaptive_baseline_progress_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->learning_target = LEARNING_MIN_SAMPLES;
    out->learning_duration_ms = LEARNING_DURATION_US / 1000LL;
    if (!ab) return;

    int64_t elapsed_us = esp_timer_get_time() - ab->start_time_us;
    if (elapsed_us < 0) elapsed_us = 0;
    out->elapsed_ms = elapsed_us / 1000LL;
    out->learning_samples = ab->temperature.n;
    out->ready = adaptive_baseline_ready(ab);
    out->gas_stable = elapsed_us >= GAS_STABLE_DURATION_US;
    int64_t remain_us = GAS_STABLE_DURATION_US - elapsed_us;
    out->gas_remaining_ms = remain_us > 0 ? remain_us / 1000LL : 0;
}

static float contribution_from_z(float z, float start, float span)
{
    z = fabsf(z);
    if (z <= start) return 0.0f;
    float v = (z - start) / span;
    if (v > 1.0f) v = 1.0f;
    return v;
}

float adaptive_baseline_anomaly_score(adaptive_baseline_t *ab, const sensor_data_t *s)
{
    if (!ab || !sensor_sample_looks_valid(s)) return 0.0f;
    if (!adaptive_baseline_ready(ab)) return 0.0f;

    int64_t elapsed = esp_timer_get_time() - ab->start_time_us;
    bool gas_stable = elapsed >= GAS_STABLE_DURATION_US;

    float score_sum = 0.0f;
    float weight_sum = 0.0f;
    int primary_count = 0;

    float temp_score = contribution_from_z(baseline_zscore(&ab->temperature, s->temperature), 3.5f, 3.5f);
    if (temp_score > 0.0f) {
        score_sum += temp_score * 0.35f;
        weight_sum += 0.35f;
        primary_count++;
    }

    float smoke_z = fabsf(baseline_zscore(&ab->smoke, (float)s->smoke_raw));
    if (smoke_z > 3.0f && (float)s->smoke_raw > ab->smoke.mean + 120.0f) {
        score_sum += contribution_from_z(smoke_z, 3.0f, 3.0f) * 0.45f;
        weight_sum += 0.45f;
        primary_count++;
    }

    if (gas_stable && s->co2_ppm >= 900 && fabsf((float)s->co2_ppm - ab->co2.mean) > 220.0f) {
        float co2_score = contribution_from_z(baseline_zscore(&ab->co2, (float)s->co2_ppm), 3.5f, 4.0f);
        if (co2_score > 0.0f) {
            score_sum += co2_score * 0.12f;
            weight_sum += 0.12f;
        }
    }

    if (gas_stable && s->tvoc_ppb >= 120 && fabsf((float)s->tvoc_ppb - ab->tvoc.mean) > 80.0f) {
        float tvoc_score = contribution_from_z(baseline_zscore(&ab->tvoc, (float)s->tvoc_ppb), 3.5f, 5.0f);
        if (tvoc_score > 0.0f) {
            score_sum += tvoc_score * 0.08f;
            weight_sum += 0.08f;
        }
    }

    if (weight_sum <= 0.0f) return 0.0f;

    float score = score_sum / weight_sum;
    if (primary_count == 0) score *= 0.15f;       /* gas-only: concern, not alarm */
    else if (weight_sum < 0.5f) score *= 0.35f;   /* single primary evidence */

    if (score > 1.0f) score = 1.0f;
    return score;
}

const char *adaptive_baseline_status_text(adaptive_baseline_t *ab)
{
    static char buf[40];
    if (!ab) return "";
    if (adaptive_baseline_ready(ab)) {
        int64_t elapsed = (esp_timer_get_time() - ab->start_time_us) / 1000000LL;
        if (elapsed < (GAS_STABLE_DURATION_US / 1000000LL)) {
            snprintf(buf, sizeof(buf), "Gas stabilizing %llds",
                     (long long)((GAS_STABLE_DURATION_US / 1000000LL) - elapsed));
            return buf;
        }
        return "Baseline ready";
    }

    int64_t elapsed = (esp_timer_get_time() - ab->start_time_us) / 1000000LL;
    int remain = (int)(LEARNING_DURATION_US / 1000000LL - elapsed);
    if (remain < 0) remain = 0;
    snprintf(buf, sizeof(buf), "Learning %ds (%d/%d)", remain, ab->temperature.n, LEARNING_MIN_SAMPLES);
    return buf;
}
