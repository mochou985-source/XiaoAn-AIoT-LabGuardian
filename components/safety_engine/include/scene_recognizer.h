#pragma once

/* ================================================================
 * scene_recognizer — 基于传感器组合模式的场景识别
 * ----------------------------------------------------------------
 * 6 种场景，优先级从高到低：
 *   FIRE_RISK > OVERHEATING > TEMP_HIGH > CHEMICAL_LEAK > CO2_HIGH > NORMAL
 * 基线就绪时用 z-score，否则用绝对阈值兜底
 * ================================================================ */

#include "sensor_manager.h"
#include "adaptive_baseline.h"
#include <stdint.h>

typedef enum {
    SCENE_NORMAL = 0,
    SCENE_CO2_HIGH,       /* CO2 蓄积（通风不足）            */
    SCENE_CHEMICAL_LEAK,  /* 挥发性气体泄漏（TVOC + CO2↑）    */
    SCENE_TEMP_HIGH,      /* 温度异常（仅温度偏高，无烟雾）    */
    SCENE_OVERHEATING,    /* 设备过热（温度 + 烟雾同时偏高）   */
    SCENE_FIRE_RISK,      /* 火灾风险（烟雾主导）             */
    SCENE_COUNT,
} scene_id_t;

typedef struct {
    scene_id_t  id;
    float       confidence;  /* 0~1 */
    const char *name;        /* ASCII，供串口日志            */
    const char *ui_text;     /* LVGL 字体安全中文（已验证字符）*/
    const char *tts_text;    /* TTS UTF-8（无字符限制）      */
} scene_result_t;

/* 识别当前传感器数据所属场景
 * ab 可为 NULL（退化为纯阈值模式） */
scene_result_t scene_identify(const sensor_data_t *s,
                               const adaptive_baseline_t *ab);
