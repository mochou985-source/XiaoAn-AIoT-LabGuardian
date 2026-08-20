#pragma once

/* ================================================================
 * adaptive_baseline — Welford 在线基线学习 + 3σ 异常检测
 * ----------------------------------------------------------------
 * O(1) 空间，不需要存储历史数据
 * 30s 学习期后自动启用异常检测
 * ================================================================ */

#include "sensor_manager.h"
#include <stdbool.h>
#include <stdint.h>

/* ── 单指标 Welford 基线 ───────────────────────────────────────── */
typedef struct {
    float mean;         /* 滑动均值 */
    float m2;           /* 平方差累加 (用于计算方差) */
    int   n;            /* 样本数 */
    bool  learned;      /* 30s 后置 true */
    float min_sigma;    /* 最小标准差下限，防止基线过紧导致正常波动误报 */
} baseline_metric_t;

void baseline_metric_init(baseline_metric_t *b);
void baseline_metric_update(baseline_metric_t *b, float value);

/* 返回 z-score: 偏离均值多少个标准差 (>3 = 异常) */
float baseline_zscore(baseline_metric_t *b, float value);

/* ── 多指标基线 ────────────────────────────────────────────────── */
typedef struct {
    baseline_metric_t temperature;
    baseline_metric_t humidity;
    baseline_metric_t co2;
    baseline_metric_t tvoc;
    baseline_metric_t smoke;
    int64_t           start_time_us;
} adaptive_baseline_t;

typedef struct {
    bool    ready;
    int64_t elapsed_ms;
    int     learning_samples;
    int     learning_target;
    int64_t learning_duration_ms;
    bool    gas_stable;
    int64_t gas_remaining_ms;
} adaptive_baseline_progress_t;

void adaptive_baseline_init(adaptive_baseline_t *ab);

/* 喂入一帧传感器数据，学习期结束自动切换 */
void adaptive_baseline_feed(adaptive_baseline_t *ab, const sensor_data_t *s);

/* 学习是否完成 */
bool adaptive_baseline_ready(adaptive_baseline_t *ab);

/* Read-only progress for an API/UI.  This describes the P4 baseline learner,
 * not any S3 sensor self-test or warm-up state. */
void adaptive_baseline_get_progress(adaptive_baseline_t *ab,
                                    adaptive_baseline_progress_t *out);

/* 综合异常度 0-1: 每个偏离 3σ 的指标贡献一部分 */
float adaptive_baseline_anomaly_score(adaptive_baseline_t *ab, const sensor_data_t *s);

/* 获取各指标学习状态文本（供 UI 显示） */
const char *adaptive_baseline_status_text(adaptive_baseline_t *ab);
