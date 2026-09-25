#pragma once

/* ================================================================
 * llm_client — 字节火山 Ark（豆包）LLM/VLM 调用客户端
 * ----------------------------------------------------------------
 * 三种模态接入：
 *   1. 文字模态（CFG_LLM_TEXT_MODEL_ID）
 *        - llm_client_analyze_alarm  : 同步报警分析
 *        - llm_client_analyze_async  : 异步报警分析（任务自销毁）
 *        - llm_client_generate_report_async : 日报生成
 *        - llm_client_parse_voice_intent    : 同步意图理解（短文本）
 *   2. 视觉模态（CFG_LLM_VISION_MODEL_ID）
 *        - llm_client_analyze_image_async   : JPEG + prompt
 *   3. （TODO）流式输出
 *
 * API_KEY / endpoint / 超时 见 project_config.h 的 CFG_LLM_*。
 * ================================================================ */

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "project_config.h"
#include "sensor_manager.h"
#include "voice_transport.h"

/* 异步调用结果回调：err==ESP_OK 时 result 有效 */
typedef void (*llm_result_cb_t)(esp_err_t err, const char *result);

/* 模块初始化（当前仅打印日志；HTTP client 在每次调用时即时构造） */
esp_err_t llm_client_init(void);

/* Synchronous, read-only foreground SSE lane. Callback receives borrowed
 * natural-language text chunks; no partial JSON and no tool execution.
 * Caller keeps reply storage alive for this function. */
typedef esp_err_t (*llm_text_delta_cb_t)(const char *text, void *user);
esp_err_t llm_client_voice_stream(const char *user_text, const sensor_data_t *sensor,
                                llm_text_delta_cb_t on_delta,
                                voice_cancel_fn_t cancelled, void *user,
                                char *reply, size_t reply_capacity);

/* ── 文字模态：环境报警分析 ─────────────────────────────────────── */
/* 同步：阻塞当前任务直到拿到响应（适合 LCD 立刻显示等场景） */
esp_err_t llm_client_analyze_alarm(const sensor_data_t *data,
                                    char *response_buf, size_t buf_len);

/* 异步：后台 task 内执行 HTTP，完成后通过 cb 回调 */
esp_err_t llm_client_analyze_async(const sensor_data_t *data,
                                    llm_result_cb_t cb);

/* ── 视觉模态：图片 + 文字提示 → VLM 分析（异步） ───────────────── */
/* jpeg/jpeg_len 为摄像头抓帧；传 NULL/0 时退化为纯文字请求 */
esp_err_t llm_client_analyze_image_async(const uint8_t *jpeg, size_t jpeg_len,
                                          const char    *prompt,
                                          llm_result_cb_t cb);

/* ── 日报生成：data_summary 文字 → LLM 润色为正式报告（异步） ──── */
esp_err_t llm_client_generate_report_async(const char *data_summary,
                                            llm_result_cb_t cb);

/* ── 语音意图理解：ASR 文字 → 结构化指令（同步，短文本快速） ──── */
esp_err_t llm_client_parse_voice_intent(const char *asr_text,
                                         char *intent_buf, size_t buf_len);

/* ── 语音对话 Agent（Function Calling + 多轮工具循环） ──────────── */
typedef enum {
    VOICE_RESULT_TEXT = 0,       /* 最终文本回复（含 LLM 对工具结果的推理） */
    VOICE_RESULT_FUNCTION_CALL,  /* 备用：工具执行器未注册时回退 */
} voice_result_type_t;

/* 语音对话结果回调 */
typedef void (*voice_chat_cb_t)(voice_result_type_t type,
                                 const char *content,
                                 const char *arguments);

/* 工具执行器：main.c 注册，Agent 循环内调用；返回工具结果字符串（静态/堆均可） */
typedef const char *(*tool_executor_t)(const char *fn_name, const char *args);

/* 注册工具执行器（在 llm_client_init 之后调用一次） */
void llm_client_set_tool_executor(tool_executor_t fn);

/* Explicitly end the current voice/experiment session and clear local history.
 * Call when the user says “结束对话” or when switching to another operator. */
void llm_client_voice_session_reset(void);

/* Web and voice share one bounded experiment context.  The Web console posts
 * a JSON object with experiment/goal/stage/components/target_parameters/
 * measurement/pending_question.  It is intentionally context only: this API
 * cannot execute an actuator command or invoke the cloud model. */
esp_err_t llm_client_sync_experiment_context_json(const char *json);

/* Return the current shared experiment context as compact JSON. */
esp_err_t llm_client_get_experiment_context_json(char *out, size_t out_size);

/* 异步：用户语音文字 + 传感器状态 → Agent 循环（最多 3 轮工具调用） */
esp_err_t llm_client_voice_chat_async(const char *user_text,
                                       const sensor_data_t *sensor,
                                       voice_chat_cb_t cb);

/* LAN voice fallback.  It receives recognised text only and never executes a
 * tool.  The normal connected voice path is the Doubao Agent. */
esp_err_t llm_client_voice_lan_chat_async(const char *user_text,
                                          const sensor_data_t *sensor,
                                          voice_chat_cb_t cb);

/* 异步：本地动作已执行后，仅让大模型生成自然语言反馈；不再携带工具，避免重复执行动作 */
esp_err_t llm_client_voice_followup_async(const char *user_text,
                                          const char *action_result,
                                          const sensor_data_t *sensor,
                                          voice_chat_cb_t cb);
