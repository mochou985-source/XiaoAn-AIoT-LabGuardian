#pragma once

/* ================================================================
 * vision_manager — 视觉感知（人脸识别 + VLM 场景分析）
 * ----------------------------------------------------------------
 * 两条并行链路：
 *   1. 本地人脸检测/识别（基于 ESP-WHO，目前为占位实现）
 *   2. 云端 VLM 场景理解（豆包视觉模型）：
 *        prompt + JPEG → LLM_VISION_MODEL_ID → 文字描述
 *        用于 PPE 合规检查、危险行为发现、化学品泄漏识别等。
 *
 * 摄像头分辨率 / 帧率定义见 project_config.h 的 CFG_CAM_*。
 * ================================================================ */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 人脸识别结果回调：jpeg_buf 可为 NULL（仅元数据） */
typedef void (*vision_face_cb_t)(bool authorized, const char *name,
                                  const uint8_t *jpeg_buf, size_t jpeg_len);

/* VLM 场景分析回调：description 为模型返回的文字总结 */
typedef void (*vision_vlm_cb_t)(esp_err_t err, const char *description);

/* ── 内置 Prompt 模板（电子实验室巡检） ──────────────────── */
#define VISION_PROMPT_ELEC_LAB \
    "你是电子实验室安全巡检员。只依据照片中清晰可见的证据判断，" \
    "只返回一个完整JSON对象，不要Markdown，不要其他文字。所有字段必须出现。\n" \
    "返回格式：" \
    "{\"person_count\":0,\"visible_fire\":false,\"visible_smoke\":false," \
    "\"solder_iron_visible\":false,\"solder_iron_safe\":true," \
    "\"hotair_visible\":false,\"hotair_safe\":true," \
    "\"psu_visible\":false,\"psu_off\":true," \
    "\"workspace_visible\":false,\"workspace_tidy\":true," \
    "\"unsafe_action\":false,\"unsafe_action_detail\":\"无\"," \
    "\"image_quality\":\"clear\",\"confidence\":0.0," \
    "\"summary\":\"现场简短结论\",\"risk_reason\":\"可见风险依据\"," \
    "\"recommended_action\":\"下一步处置建议\"}\n" \
    "重点检查：实验台是否存在摆放杂乱、线缆或探头缠绕、杜邦线跨过热源、" \
    "面包板/模块/元件散落、工具未归位、纸张/液体/易燃物靠近电源或热工具、" \
    "电烙铁/热风枪/可调电源状态异常。\n" \
    "判定规则：\n" \
    "1. 看不见或看不清设备时，visible=false，safe/off/tidy保持true，不能猜测异常。\n" \
    "2. 电烙铁明确未归位、靠近纸张线缆或仍在工作，才令solder_iron_safe=false。\n" \
    "3. 热风枪明确未归位、靠近线缆/元件或仍在工作，才令hotair_safe=false。\n" \
    "4. 只有明确看见可调电源仍通电或输出状态可疑，才令psu_off=false。\n" \
    "5. 只要清晰看到线缆缠绕、工具/元件散落、实验台明显未整理、关键器材未归位，" \
    "就令workspace_visible=true且workspace_tidy=false；risk_reason说明具体杂乱点。\n" \
    "6. unsafe_action只在看见具体违规行为时为true，并在detail中说明；仅有人在场不能判违规。\n" \
    "7. visible_fire只表示实际明火，visible_smoke只表示可见烟雾，不能把灯光、反光或模糊当火烟。\n" \
    "8. image_quality只能为clear或limited；confidence为0到1。summary、risk_reason、recommended_action使用简短中文。"

/* ── 生命周期 ───────────────────────────────────────────────────── */
esp_err_t vision_manager_init(void);

/* 获取当前流的宽高和像素格式 */
void vision_manager_get_frame_info(uint32_t *width, uint32_t *height, uint32_t *pixel_format);

/* 当前帧是否为 RGB565（可直接用于 LVGL 显示） */
bool vision_manager_is_rgb565(void);

/* 捕获一帧（RGB565 或 RAW，取决于传感器 ISP 配置） */
/* 注意：调用方使用完 out_data 后必须调用 vision_buffer_release() 归还 */
esp_err_t vision_manager_capture_frame(uint8_t **out_data, size_t *out_len,
                                        uint32_t timeout_ms);

/* 归还上一帧的 DMA 缓冲区 */
void vision_buffer_release(void);

/* RGB565 最近邻降采样（屏显前缩到显示窗大小，避免 LVGL 每帧缩放整帧掉帧） */
void vision_manager_downscale_rgb565(const uint8_t *src, uint32_t sw, uint32_t sh,
                                     uint8_t *dst, uint32_t dw, uint32_t dh);

/* 屏显专用：盒式均值降采样 + tone-map 融合（抗锯齿、更清晰、一遍过）。
 * 必须在持有捕获锁期间调用（capture_frame 与 vision_buffer_release 之间）。 */
void vision_manager_downscale_tonemap_rgb565(const uint8_t *src, uint32_t sw, uint32_t sh,
                                             uint8_t *dst, uint32_t dw, uint32_t dh);

/* 屏显快路径：最近邻降采样 + tone-map（只读输出像素数，高分辨率源下快数倍，
 * 用于追求帧率/流畅、可接受较低屏显画质的场景）。同样需在持捕获锁期间调用。 */
void vision_manager_downscale_nearest_tonemap_rgb565(const uint8_t *src, uint32_t sw, uint32_t sh,
                                                     uint8_t *dst, uint32_t dw, uint32_t dh);

/* 单次帧处理：抓一张图，运行人脸检测；由 vision_task 在循环里高频调用 */
void      vision_manager_process_frame(void);

/* 注册人脸识别结果回调（新检测到人脸时触发） */
void      vision_manager_register_face_cb(vision_face_cb_t cb);

/* ── 人脸库管理 ─────────────────────────────────────────────────── */
esp_err_t vision_manager_enroll_face(const char *name);
esp_err_t vision_manager_delete_face(const char *name);
int       vision_manager_get_enrolled_count(void);

/* ── VLM 场景分析（异步） ───────────────────────────────────────── */
/* 抓取当前帧并提交给视觉大模型，结果通过 cb 异步返回 */
esp_err_t vision_manager_analyze_scene(const char *prompt, vision_vlm_cb_t cb);

/* ── 运行时调色（白平衡每通道增益 + 高光压制，网页实时调）────────
 * 单位均为百分比：100=中性；wb_* 范围 30-300，hilight 范围 20-100。
 * 任一参数传 <0 表示保持不变。改完立即重建 LUT，下一帧生效。     */
void vision_manager_set_color(int wb_r, int wb_g, int wb_b, int hilight);
void vision_manager_get_color(int *wb_r, int *wb_g, int *wb_b, int *hilight);

/* 把当前色彩参数存入 NVS（掉电不丢，开机自动恢复）。
 * 不要每次 set_color 都调（拖滑块会狂写 flash）；在调节结束时调一次。 */
void vision_manager_save_color(void);

/* ── 抓一帧并硬件编码为 JPEG（供 cam_web 的 MJPEG 流 / 快照） ──────
 * 成功时 *jpeg_out 为分配好的缓冲，调用方用完后必须 free()。
 * quality: 1-100（越大越清晰、文件越大）。仅支持 RGB565 帧。      */
esp_err_t vision_manager_capture_jpeg(uint8_t **jpeg_out, size_t *jpeg_len,
                                      uint8_t quality);

/* ── 巡检快照回调（JPEG 编码完成后触发，用于上传到 MQTT/网页） ── */
typedef void (*vision_snap_cb_t)(const uint8_t *jpeg, size_t len);
void vision_manager_set_snap_cb(vision_snap_cb_t cb);

/* Bridge APIs for a future local face backend on the P4 camera path.
 * The current implementation returns ESP_ERR_NOT_SUPPORTED so the app can
 * fall back to the existing K230 path without losing functionality.
 */
esp_err_t vision_manager_face_verify_once(void);
esp_err_t vision_manager_face_register(const char *name);
esp_err_t vision_manager_face_delete(const char *name);
int       vision_manager_face_count(void);

#ifdef __cplusplus
}
#endif
