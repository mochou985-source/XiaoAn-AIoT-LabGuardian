#pragma once

/* ================================================================
 * ds_fusion — Dempster-Shafer 证据融合
 * ----------------------------------------------------------------
 * 二假设框架: Θ = {Normal, Abnormal}
 * 三证据源: 传感器阈值、自适应基线、VLM视觉
 * Dempster 组合规则融合独立证据 → 统一风险信度
 * ================================================================ */

#include <stdbool.h>
#include <stdint.h>

/* ── 基本概率赋值 (BPA / mass function) ────────────────────────── */
typedef struct {
    float m_normal;     /* m({Normal}) */
    float m_abnormal;   /* m({Abnormal}) */
    float m_uncertain;  /* m(Θ) = 不确定性 */
} ds_mass_t;

/* ── 证据源标识 ────────────────────────────────────────────────── */
typedef enum {
    DS_SRC_SENSOR   = 0,
    DS_SRC_BASELINE = 1,
    DS_SRC_VLM      = 2,
    DS_SRC_COUNT    = 3,
} ds_source_t;

/* ── 融合上下文 ────────────────────────────────────────────────── */
typedef struct {
    ds_mass_t evidence[DS_SRC_COUNT];
    int64_t   timestamp[DS_SRC_COUNT];  /* 各源最后更新时间 (us) */
    float     reliability[DS_SRC_COUNT]; /* 源可靠度上限 */
    int       vlm_decay_sec;            /* VLM证据衰减时间(秒) */
} ds_fusion_ctx_t;

/* ── API ───────────────────────────────────────────────────────── */

/* 初始化融合上下文 (默认可靠度: sensor=0.85, baseline=0.75, vlm=0.70) */
void ds_fusion_init(ds_fusion_ctx_t *ctx);

/* 风险值(0-1) → BPA，reliability 限制最大信度 */
ds_mass_t ds_risk_to_mass(float risk, float reliability);

/* Dempster 组合规则: 融合两个独立 BPA */
ds_mass_t ds_combine(ds_mass_t e1, ds_mass_t e2);

/* 更新指定证据源 */
void ds_update_sensor(ds_fusion_ctx_t *ctx, float risk_score);
void ds_update_baseline(ds_fusion_ctx_t *ctx, float anomaly_score);
void ds_update_vlm(ds_fusion_ctx_t *ctx, float vlm_risk);

/* 融合所有有效证据，返回异常信度 Bel({Abnormal}) ∈ [0,1] */
float ds_fuse_all(ds_fusion_ctx_t *ctx);

/* 获取当前冲突度 K (调试用，K>0.7 表示证据严重矛盾) */
float ds_get_conflict(ds_fusion_ctx_t *ctx);
