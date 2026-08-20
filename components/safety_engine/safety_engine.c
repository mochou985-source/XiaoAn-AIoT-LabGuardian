/* ================================================================
 * safety_engine.c — Action 总线 + Tier1 硬规则 + 控制 FSM
 * ================================================================ */

#include "safety_engine.h"

#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "uart_sensor.h"

static const char *TAG = "Safety";
static action_cb_t s_action_cb = NULL;

void safety_engine_set_action_cb(action_cb_t cb) { s_action_cb = cb; }

/* ══════════════════════════════════════════════════════════════════
 * Action 总线 — 唯一出口
 * ══════════════════════════════════════════════════════════════════ */
void action_execute(action_t *a)
{
    if (!a) return;
    ESP_LOGI(TAG, "Action [tier%d][L%d][%s]: %s",
             a->tier, a->level,
             a->type == ACT_SPEAK ? "SPEAK" :
             a->type == ACT_BUZZER ? "BUZZER" :
             a->type == ACT_PUSH ? "PUSH" :
             a->type == ACT_UI_ALERT ? "UI_ALERT" :
             a->type == ACT_UI_HINT ? "UI_HINT" :
             a->type == ACT_MQTT ? "MQTT" : "LOG",
             a->content);

    switch (a->type) {
    case ACT_BUZZER:
        for (int i = 0; i < 3; i++) {
            uart_sensor_send_cmd("CMD:BUZ:1");   /* 蜂鸣器在 S3 GPIO2 */
            vTaskDelay(pdMS_TO_TICKS(300));
            uart_sensor_send_cmd("CMD:BUZ:0");
            vTaskDelay(pdMS_TO_TICKS(150));
        }
        break;
    case ACT_SPEAK:
    case ACT_PUSH:
    case ACT_UI_ALERT:
    case ACT_UI_HINT:
    case ACT_MQTT:
    case ACT_LOG:
        if (s_action_cb) s_action_cb(a);
        break;
    }
}

/* ══════════════════════════════════════════════════════════════════
 * Tier 1 — 硬规则（不依赖 AI / 网络）
 * ══════════════════════════════════════════════════════════════════ */
bool tier1_check(sensor_data_t *s)
{
    if (!s) return false;
    bool fired = false;

    /* 防抖：MQTT alarm 每种类型只在条件首次触发时发一次，条件消失后复位 */
    static bool sent_smoke = false, sent_co2 = false, sent_temp = false;
    static bool sent_co2_warn = false, sent_temp_warn = false;
    if (s->smoke_raw <= 1800) sent_smoke    = false;
    if (s->co2_ppm   <= 2000) sent_co2      = false;
    if (s->temperature <= 80.0f) sent_temp  = false;
    if (s->co2_ppm   <= 1000) sent_co2_warn = false;
    if (s->temperature <= 40.0f) sent_temp_warn = false;

    /* ── 极端阈值：每个条件单独发 BUZZER / UI / PUSH / MQTT，
     *    最后统一发 1 条合并语音，避免 TTS 队列连续播报多句 ── */
    bool ext_smoke = (s->smoke_raw > 1800);
    bool ext_co2   = (s->co2_ppm > 2000);
    bool ext_temp  = (s->temperature > 80.0f);

    if (ext_smoke) {
        action_execute(&(action_t){
            .type = ACT_BUZZER, .level = 5, .tier = 1, .content = "烟雾过高"
        });
        action_execute(&(action_t){
            .type = ACT_UI_ALERT, .level = 5, .tier = 1, .content = "烟雾报警"
        });
        action_execute(&(action_t){
            .type = ACT_PUSH, .level = 5, .tier = 1, .content = "烟雾浓度严重超标"
        });
        if (!sent_smoke) {
            action_execute(&(action_t){
                .type = ACT_MQTT, .level = 5, .tier = 1, .content = "smoke_critical"
            });
            sent_smoke = true;
        }
        fired = true;
    }

    if (ext_co2) {
        action_execute(&(action_t){
            .type = ACT_BUZZER, .level = 4, .tier = 1, .content = "CO2 过高"
        });
        action_execute(&(action_t){
            .type = ACT_UI_ALERT, .level = 4, .tier = 1, .content = "CO2过高报警"
        });
        if (!sent_co2) {
            action_execute(&(action_t){
                .type = ACT_MQTT, .level = 4, .tier = 1, .content = "co2_critical"
            });
            sent_co2 = true;
        }
        fired = true;
    }

    if (ext_temp) {
        action_execute(&(action_t){
            .type = ACT_BUZZER, .level = 5, .tier = 1, .content = "温度过高"
        });
        action_execute(&(action_t){
            .type = ACT_PUSH, .level = 5, .tier = 1, .content = "实验室温度严重超标"
        });
        action_execute(&(action_t){
            .type = ACT_UI_ALERT, .level = 5, .tier = 1, .content = "温度过高报警"
        });
        if (!sent_temp) {
            action_execute(&(action_t){
                .type = ACT_MQTT, .level = 5, .tier = 1, .content = "temp_critical"
            });
            sent_temp = true;
        }
        fired = true;
    }

    /* ── 合并语音：多条件同时触发只播一句，避免 TTS 队列叠加 ── */
    if (ext_smoke || ext_co2 || ext_temp) {
        action_t speak_act = { .type = ACT_SPEAK, .level = 5, .tier = 1 };
        int combo = (int)ext_smoke + (int)ext_co2 + (int)ext_temp;
        const char *msg = (combo >= 2)   ? "多项指标严重超标，请立即开窗通风并检查" :
                          ext_smoke      ? "检测到烟雾，请立即检查" :
                          ext_co2        ? "二氧化碳浓度过高，请立即通风" :
                                           "温度严重超标，请立即撤离";
        snprintf(speak_act.content, sizeof(speak_act.content), "%s", msg);
        action_execute(&speak_act);
    }

    /* ── 预警阈值：低级别提示（后续由 Tier2 增强） ── */
    if (s->co2_ppm > 1000 && s->co2_ppm <= 2000) {
        action_execute(&(action_t){
            .type = ACT_UI_ALERT, .level = 2, .tier = 1,
            .content = "CO2 数值异常, 请通风"
        });
        if (!sent_co2_warn) {
            action_execute(&(action_t){
                .type = ACT_MQTT, .level = 2, .tier = 1,
                .content = "co2_elevated"
            });
            sent_co2_warn = true;
        }
    }

    if (s->temperature > 40.0f && s->temperature <= 80.0f) {
        action_execute(&(action_t){
            .type = ACT_UI_ALERT, .level = 2, .tier = 1,
            .content = "温度异常, 请注意"
        });
        if (!sent_temp_warn) {
            action_execute(&(action_t){
                .type = ACT_MQTT, .level = 2, .tier = 1,
                .content = "temp_elevated"
            });
            sent_temp_warn = true;
        }
    }

    /* ── 排风扇自动联动：空气质量/温度异常时开，恢复后关 ──
     *    与蜂鸣器一样经 UART 下发到 S3（GPIO41）。仅在状态翻转时
     *    下发命令，避免每帧刷 UART。语音/手动调用走同一条命令通道，
     *    不冲突（最后一条命令生效）。 */
    static bool s_fan_on = false;
    bool need_vent = ext_smoke || ext_co2 || ext_temp ||
                     (s->co2_ppm > 1000) || (s->temperature > 40.0f) ||
                     (s->tvoc_ppb > 500);
    if (need_vent && !s_fan_on) {
        uart_sensor_send_cmd("CMD:FAN:100");   /* 排风扇全速 */
        ESP_LOGI(TAG, "Fan ON (ventilation: air/temp abnormal)");
        s_fan_on = true;
    } else if (!need_vent && s_fan_on) {
        uart_sensor_send_cmd("CMD:FAN:0");
        ESP_LOGI(TAG, "Fan OFF (recovered)");
        s_fan_on = false;
    }

    return fired;
}

/* ══════════════════════════════════════════════════════════════════
 * 风险评分 — 传感器数据 → 0-1 归一化风险值
 * 后续由 Tier2 D-S 证据融合替代，当前用分段线性模型
 * ══════════════════════════════════════════════════════════════════ */
float tier1_risk_score(sensor_data_t *s)
{
    if (!s) return 0.0f;
    float risk = 0.0f;

    /* 烟雾：起点400，在1800(Tier1阈值)处达到上限 → 贡献0.55 */
    if (s->smoke_raw > 400) {
        float smoke_r = (s->smoke_raw - 400.0f) / 1400.0f;
        if (smoke_r > 1.0f) smoke_r = 1.0f;
        risk += smoke_r * 0.55f;
    }

    /* CO2：起点600，在2000(Tier1阈值)处达到上限 → 贡献0.45 */
    if (s->co2_ppm > 1000) {
        float co2_r = (s->co2_ppm - 1000.0f) / 2000.0f;
        if (co2_r > 1.0f) co2_r = 1.0f;
        risk += co2_r * 0.18f;
    }

    /* 温度：起点30，在80(Tier1阈值)处达到上限 → 贡献0.40 */
    if (s->temperature > 30.0f) {
        float temp_r = (s->temperature - 30.0f) / 50.0f;
        if (temp_r > 1.0f) temp_r = 1.0f;
        risk += temp_r * 0.40f;
    }

    if (risk > 1.0f) risk = 1.0f;
    return risk;
}

/* ── 带基线的风险评分：基线就绪后温度用 z-score 相对偏差 ──
 *   实验室正常 25°C，若升至 28°C（+3°C, z≈2.0），旧算法贡献 0；
 *   新算法将 z>1.5 映射为 0→0.40 的线性风险，比固定 30°C 阈值更灵敏。 */
float tier1_risk_score_with_baseline(sensor_data_t *s, adaptive_baseline_t *ab)
{
    if (!s) return 0.0f;
    float risk = 0.0f;
    bool  baseline_ready = ab && adaptive_baseline_ready((adaptive_baseline_t *)ab);

    /* 烟雾：固定阈值（MQ-2 不受温度影响） */
    if (s->smoke_raw > 400) {
        float smoke_r = (s->smoke_raw - 400.0f) / 1400.0f;
        if (smoke_r > 1.0f) smoke_r = 1.0f;
        risk += smoke_r * 0.55f;
    }

    /* CO2：固定阈值 */
    if (s->co2_ppm > 1000) {
        float co2_r = (s->co2_ppm - 1000.0f) / 2000.0f;
        if (co2_r > 1.0f) co2_r = 1.0f;
        risk += co2_r * 0.18f;
    }

    /* 温度：基线就绪时用 z-score 相对偏差，否则退化为固定 30°C 阈值 */
    if (baseline_ready) {
        float z = fabsf(baseline_zscore((baseline_metric_t *)&ab->temperature,
                                        s->temperature));
        /* z=1.5~5.0 映射到 0~0.40，对应 ~2.25°C~7.5°C 偏离（min_sigma=1.5）
         * z<1.5（正常波动）贡献 0，z≥5 达到上限 */
        if (z > 1.5f) {
            float temp_r = (z - 1.5f) / 3.5f;
            if (temp_r > 1.0f) temp_r = 1.0f;
            risk += temp_r * 0.40f;
        }
    } else {
        /* 回退：固定 30°C 阈值 */
        if (s->temperature > 30.0f) {
            float temp_r = (s->temperature - 30.0f) / 50.0f;
            if (temp_r > 1.0f) temp_r = 1.0f;
            risk += temp_r * 0.40f;
        }
    }

    if (risk > 1.0f) risk = 1.0f;
    return risk;
}

/* ══════════════════════════════════════════════════════════════════
 * 控制 FSM
 *   S_LEARNING → S_NORMAL → S_ALERT → S_ACTION → S_RECOVERY
 * ══════════════════════════════════════════════════════════════════ */
void fsm_init(control_fsm_t *fsm)
{
    fsm->state            = S_LEARNING;
    fsm->fused_risk       = 0.0f;
    fsm->state_entered    = esp_timer_get_time();
    fsm->alert_confirm_ms = 3000;
    fsm->recovery_ms      = 30000;
}

void fsm_tick(control_fsm_t *fsm, float incoming_risk)
{
    if (!fsm) return;
    int64_t now = esp_timer_get_time();
    int64_t elapsed = (now - fsm->state_entered) / 1000; /* ms */

    fsm->fused_risk = incoming_risk;

    switch (fsm->state) {
    case S_LEARNING:
        /* 30 秒后自动进入 NORMAL（对齐 adaptive_baseline 学习窗口） */
        if (elapsed > 90000) {
            fsm->state = S_NORMAL;
            fsm->state_entered = now;
            ESP_LOGI(TAG, "FSM: LEARNING → NORMAL");
        }
        break;

    case S_NORMAL:
        if (incoming_risk > 0.8f) {
            fsm->state = S_ALERT;
            fsm->state_entered = now;
            ESP_LOGI(TAG, "FSM: NORMAL → ALERT (risk=%.2f)", incoming_risk);
        }
        break;

    case S_ALERT:
        /* 防抖：风险持续超过阈值才升级 */
        if (elapsed > fsm->alert_confirm_ms) {
            if (incoming_risk > 0.8f) {
                fsm->state = S_ACTION;
                fsm->state_entered = now;
                ESP_LOGI(TAG, "FSM: ALERT → ACTION confirmed");
            } else {
                /* 虚惊一场，降回 NORMAL */
                fsm->state = S_NORMAL;
                fsm->state_entered = now;
                ESP_LOGI(TAG, "FSM: ALERT → NORMAL (false alarm)");
            }
        }
        break;

    case S_ACTION:
        /* 执行响应后进入恢复观察 */
        if (elapsed > 2000) {
            fsm->state = S_RECOVERY;
            fsm->state_entered = now;
            ESP_LOGI(TAG, "FSM: ACTION → RECOVERY");
        }
        break;

    case S_RECOVERY:
        if (elapsed > fsm->recovery_ms && incoming_risk < 0.3f) {
            fsm->state = S_NORMAL;
            fsm->state_entered = now;
            ESP_LOGI(TAG, "FSM: RECOVERY → NORMAL");
        }
        break;
    }
}

const char *fsm_state_name(fsm_state_t s)
{
    switch (s) {
    case S_LEARNING:  return "Learning";
    case S_NORMAL:    return "Normal";
    case S_ALERT:     return "Alert";
    case S_ACTION:    return "Action";
    case S_RECOVERY:  return "Recovery";
    default:          return "?";
    }
}

/* ══════════════════════════════════════════════════════════════════
 * 模块初始化
 * ══════════════════════════════════════════════════════════════════ */
esp_err_t safety_engine_init(void)
{
    ESP_LOGI(TAG, "Safety engine initialized (Tier1 OK)");
    return ESP_OK;
}
