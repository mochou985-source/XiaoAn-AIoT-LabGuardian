/* ================================================================
 * ds_fusion.c — Dempster-Shafer 证据融合
 * ================================================================ */

#include "ds_fusion.h"
#include <string.h>
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "DSFusion";

void ds_fusion_init(ds_fusion_ctx_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->reliability[DS_SRC_SENSOR]   = 0.85f;
    ctx->reliability[DS_SRC_BASELINE] = 0.75f;
    ctx->reliability[DS_SRC_VLM]      = 0.70f;
    ctx->vlm_decay_sec = 120;

    for (int i = 0; i < DS_SRC_COUNT; i++) {
        ctx->evidence[i].m_normal    = 0.0f;
        ctx->evidence[i].m_abnormal  = 0.0f;
        ctx->evidence[i].m_uncertain = 1.0f;
        ctx->timestamp[i] = 0;
    }
}

/* risk ∈ [0,1] → BPA，reliability 限制最大置信上限 */
ds_mass_t ds_risk_to_mass(float risk, float reliability)
{
    if (risk        < 0.0f) risk        = 0.0f;
    if (risk        > 1.0f) risk        = 1.0f;
    if (reliability < 0.0f) reliability = 0.0f;
    if (reliability > 1.0f) reliability = 1.0f;

    ds_mass_t m;
    m.m_abnormal  = risk            * reliability;
    m.m_normal    = (1.0f - risk)   * reliability;
    m.m_uncertain = 1.0f            - reliability;
    return m;
}

/* Dempster 组合规则：融合两个独立 BPA */
ds_mass_t ds_combine(ds_mass_t e1, ds_mass_t e2)
{
    /* 冲突度 K */
    float K = e1.m_normal * e2.m_abnormal + e1.m_abnormal * e2.m_normal;

    if (K >= 0.999f) {
        /* 极端矛盾 → 退回最大不确定性，避免数值爆炸 */
        ESP_LOGW(TAG, "DS: high conflict K=%.3f → uncertain", (double)K);
        return (ds_mass_t){0.0f, 0.0f, 1.0f};
    }

    float norm = 1.0f / (1.0f - K);

    ds_mass_t r;
    r.m_normal    = (e1.m_normal   * e2.m_normal    +
                     e1.m_normal   * e2.m_uncertain  +
                     e1.m_uncertain * e2.m_normal)   * norm;
    r.m_abnormal  = (e1.m_abnormal * e2.m_abnormal  +
                     e1.m_abnormal * e2.m_uncertain  +
                     e1.m_uncertain * e2.m_abnormal) * norm;
    r.m_uncertain = (e1.m_uncertain * e2.m_uncertain) * norm;
    return r;
}

static void update_source(ds_fusion_ctx_t *ctx, ds_source_t src, float risk)
{
    ctx->evidence[src]  = ds_risk_to_mass(risk, ctx->reliability[src]);
    ctx->timestamp[src] = esp_timer_get_time();
}

void ds_update_sensor  (ds_fusion_ctx_t *ctx, float risk)    { update_source(ctx, DS_SRC_SENSOR,   risk); }
void ds_update_baseline(ds_fusion_ctx_t *ctx, float anomaly) { update_source(ctx, DS_SRC_BASELINE, anomaly); }
void ds_update_vlm     (ds_fusion_ctx_t *ctx, float vlm)     { update_source(ctx, DS_SRC_VLM,      vlm); }

float ds_fuse_all(ds_fusion_ctx_t *ctx)
{
    int64_t now = esp_timer_get_time();

    /* 从"完全不确定"开始，逐一合并各源 */
    ds_mass_t combined = {0.0f, 0.0f, 1.0f};

    for (int i = 0; i < DS_SRC_COUNT; i++) {
        ds_mass_t ev = ctx->evidence[i];

        /* VLM 证据超时衰减 */
        if (i == DS_SRC_VLM && ctx->timestamp[i] > 0) {
            int64_t age_sec = (now - ctx->timestamp[i]) / 1000000LL;
            if (age_sec > ctx->vlm_decay_sec) {
                ev = (ds_mass_t){0.0f, 0.0f, 1.0f};
            }
        }

        /* 纯不确定的源不携带任何信息，跳过 */
        if (ev.m_uncertain >= 0.999f) continue;

        combined = ds_combine(combined, ev);
    }

    ESP_LOGD(TAG, "DS fused: N=%.3f A=%.3f U=%.3f → risk=%.3f",
             (double)combined.m_normal,
             (double)combined.m_abnormal,
             (double)combined.m_uncertain,
             (double)combined.m_abnormal);

    return combined.m_abnormal;
}

float ds_get_conflict(ds_fusion_ctx_t *ctx)
{
    ds_mass_t *s = &ctx->evidence[DS_SRC_SENSOR];
    ds_mass_t *b = &ctx->evidence[DS_SRC_BASELINE];
    return s->m_normal * b->m_abnormal + s->m_abnormal * b->m_normal;
}
