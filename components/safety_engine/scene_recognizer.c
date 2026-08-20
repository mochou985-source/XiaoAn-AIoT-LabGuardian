/* ================================================================
 * scene_recognizer.c — 传感器组合模式 → 场景分类
 * ================================================================ */

#include "scene_recognizer.h"
#include <math.h>
#include "esp_log.h"

static const char *TAG = "Scene";

#define SMOKE_SCENE_WARN_RAW 1600
#define SMOKE_SCENE_FIRE_RAW 2000

/* 取四个 z-score 中的最大值，用于置信度估算 */
static float max4(float a, float b, float c, float d)
{
    float m = a;
    if (b > m) m = b;
    if (c > m) m = c;
    if (d > m) m = d;
    return m;
}

scene_result_t scene_identify(const sensor_data_t *s,
                               const adaptive_baseline_t *ab)
{
    if (!s) return (scene_result_t){SCENE_NORMAL, 0.9f, "Normal", "Safe", ""};

    /* ── 计算各指标 z-score（基线就绪时） ── */
    bool  ready = ab && adaptive_baseline_ready((adaptive_baseline_t *)ab);
    float z_smoke = 0.0f, z_co2 = 0.0f, z_temp = 0.0f, z_tvoc = 0.0f;

    if (ready) {
        z_smoke = fabsf(baseline_zscore((baseline_metric_t *)&ab->smoke,
                                        (float)s->smoke_raw));
        z_co2   = fabsf(baseline_zscore((baseline_metric_t *)&ab->co2,
                                        (float)s->co2_ppm));
        z_temp  = fabsf(baseline_zscore((baseline_metric_t *)&ab->temperature,
                                        s->temperature));
        z_tvoc  = fabsf(baseline_zscore((baseline_metric_t *)&ab->tvoc,
                                        (float)s->tvoc_ppb));
    }

    /* ── 布尔判断：z-score 超阈值 OR 绝对值超阈值 ── */
    bool smoke_hi = (s->smoke_raw  > SMOKE_SCENE_WARN_RAW) || (ready && z_smoke > 3.0f);
    bool co2_hi   = (s->co2_ppm    > 700)   || z_co2   > 3.0f;
    bool temp_hi  = (s->temperature > 38.0f) || z_temp  > 3.0f;
    bool tvoc_hi  = (s->tvoc_ppb   > 150)   || z_tvoc  > 3.0f;

    /* ── 置信度：最大 z-score 归一化，基线未就绪时用绝对比例估算 ── */
    float conf;
    if (ready) {
        conf = fminf(1.0f, max4(z_smoke, z_co2, z_temp, z_tvoc) / 5.0f);
        if (conf < 0.3f) conf = 0.3f;
    } else {
        /* 基线未就绪：用绝对值粗估 */
        conf = fminf(1.0f, (float)s->smoke_raw / 1800.0f);
        if (s->co2_ppm > 1000)
            conf = fmaxf(conf, fminf(1.0f, (s->co2_ppm - 500.0f) / 1500.0f));
    }

    /* ── 场景判断（优先级从高到低） ── */

    /* 1. 火灾风险：烟雾是主导指标 */
    if (s->smoke_raw > SMOKE_SCENE_FIRE_RAW || (ready && z_smoke > 4.0f)) {
        float fire_conf = fminf(1.0f, (s->smoke_raw - (float)SMOKE_SCENE_WARN_RAW) /
                                      (float)(SMOKE_SCENE_FIRE_RAW - SMOKE_SCENE_WARN_RAW));
        if (fire_conf < 0.4f) fire_conf = 0.4f;
        ESP_LOGI(TAG, "Scene: FireRisk (smoke=%d z=%.1f conf=%.2f)",
                 s->smoke_raw, (double)z_smoke, (double)fire_conf);
        return (scene_result_t){
            SCENE_FIRE_RISK, fire_conf,
            "FireRisk", "Smoke Alarm",
            "检测到烟雾，请立即检查并通风"
        };
    }

    /* 2. 设备过热：温度 + 轻微烟雾同时偏高 */
    if (temp_hi && smoke_hi) {
        ESP_LOGI(TAG, "Scene: Overheating (temp=%.1f smoke=%d conf=%.2f)",
                 (double)s->temperature, s->smoke_raw, (double)conf);
        return (scene_result_t){
            SCENE_OVERHEATING, conf,
            "Overheating", "High Temp",
            "温度异常，请检查加热设备"
        };
    }

    /* 2.5. 温度异常：仅温度偏高（无烟雾伴随，更早期的预警）
     *       覆盖旧算法 30°C 以下盲区：实验室 25°C→29°C 可被 z-score 捕获 */
    if (temp_hi && !smoke_hi) {
        float temp_conf;
        if (ready) {
            temp_conf = fminf(1.0f, z_temp / 5.0f);
            if (temp_conf < 0.35f) temp_conf = 0.35f;
        } else {
            temp_conf = fminf(1.0f, (s->temperature - 30.0f) / 20.0f);
            if (temp_conf < 0.3f) temp_conf = 0.3f;
        }
        ESP_LOGI(TAG, "Scene: TempHigh (temp=%.1f z=%.1f conf=%.2f)",
                 (double)s->temperature, (double)z_temp, (double)temp_conf);
        return (scene_result_t){
            SCENE_TEMP_HIGH, temp_conf,
            "TempHigh", "High Temp",
            "温度持续升高，建议检查空调和散热设备"
        };
    }

    /* 3. 气体泄漏：TVOC + CO2 同时偏高（挥发性有机物特征） */
    if (tvoc_hi && co2_hi) {
        ESP_LOGI(TAG, "Scene: ChemicalLeak (tvoc=%d co2=%d conf=%.2f)",
                 s->tvoc_ppb, s->co2_ppm, (double)conf);
        return (scene_result_t){
            SCENE_CHEMICAL_LEAK, conf,
            "ChemicalLeak", "Gas Anomaly",
            "检测到异常气体，请通风并检查化学品"
        };
    }

    /* 4. CO2 蓄积：仅 CO2 偏高（通风不足，无泄漏特征） */
    if (co2_hi) {
        float co2_conf = fminf(1.0f, (s->co2_ppm - 500.0f) / 1500.0f);
        if (co2_conf < 0.3f) co2_conf = 0.3f;
        ESP_LOGI(TAG, "Scene: CO2High (co2=%d conf=%.2f)",
                 s->co2_ppm, (double)co2_conf);
        return (scene_result_t){
            SCENE_CO2_HIGH, co2_conf,
            "CO2High", "CO2 High",
            "二氧化碳浓度偏高，请开窗通风"
        };
    }

    /* 5. 正常 */
    return (scene_result_t){SCENE_NORMAL, 0.9f, "Normal", "Safe", ""};
}
