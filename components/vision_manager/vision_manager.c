/* ================================================================
 * vision_manager — 视觉感知（SC2336 MIPI CSI + V4L2）
 * ================================================================ */

#include "vision_manager.h"
#include "project_config.h"
#include "ui_manager.h"
#include "llm_client.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_video_init.h"
#include "esp_video_device.h"
#include "driver/jpeg_encode.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include <errno.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>

static const char *TAG = "VisionMgr";

/* ── 注意：必须用 heap_caps_calloc，确保 DMA 缓冲区在内部 SRAM ── */
#define CAM_DEV_PATH   ESP_VIDEO_MIPI_CSI_DEVICE_NAME  /* "/dev/video0" */
#define CAM_BUF_COUNT  3

static int s_fd = -1;
static bool s_streaming = false;
static vision_snap_cb_t s_snap_cb = NULL;

void vision_manager_set_snap_cb(vision_snap_cb_t cb) { s_snap_cb = cb; }
static void *s_buf[CAM_BUF_COUNT];
static vision_face_cb_t s_face_cb = NULL;
static SemaphoreHandle_t s_capture_mutex = NULL;

/* 当前帧格式（init 后缓存，供 UI 查询） */
static uint32_t s_fmt_width = 0;
static uint32_t s_fmt_height = 0;
static uint32_t s_fmt_pixelformat = 0;

/* ── V4L2 辅助 ─────────────────────────────────────────────────── */
static int xioctl(int fd, unsigned long request, void *arg)
{
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

/* ── tone-map LUT：sqrt 高光压制 + 每通道白平衡增益（合并预计算）──
 * 高光曲线：output = sqrt(input/max) * max * HILIGHT/100  （暗部损失极少）
 * 白平衡：  再乘以该通道增益 WB_{R,G,B}/100，超出范围则钳位。
 * R/B 各 5-bit、G 6-bit，三张独立 LUT（128 bytes），每像素 3 次查表。 */
static uint8_t s_lutR[32];   /* R 5-bit (0-31) → 5-bit */
static uint8_t s_lutG[64];   /* G 6-bit (0-63) → 6-bit */
static uint8_t s_lutB[32];   /* B 5-bit (0-31) → 5-bit */

/* 运行时色彩参数（初值取 project_config 默认，可经网页 set_color 改） */
static int s_wb_r    = CFG_CAM_WB_R_PCT;    /* 红增益 % */
static int s_wb_g    = CFG_CAM_WB_G_PCT;    /* 绿增益 % */
static int s_wb_b    = CFG_CAM_WB_B_PCT;    /* 蓝增益 % */
static int s_hilight = CFG_CAM_HILIGHT_PCT; /* 高光压制 % */

/* 对 max+1 级输入预计算曲线：sqrt 高光 × 白平衡增益，钳位到 [0,max] */
static uint8_t tone_curve(int i, int max, int wb_pct)
{
    float v = sqrtf((float)i / (float)max) * (float)max
              * (s_hilight / 100.0f)
              * (wb_pct / 100.0f) + 0.5f;
    if (v < 0.0f)            v = 0.0f;
    if (v > (float)max)      v = (float)max;
    return (uint8_t)v;
}

static void cam_build_lut(void)
{
    s_lutR[0] = s_lutG[0] = s_lutB[0] = 0;
    for (int i = 1; i < 32; i++) {
        s_lutR[i] = tone_curve(i, 31, s_wb_r);
        s_lutB[i] = tone_curve(i, 31, s_wb_b);
    }
    for (int i = 1; i < 64; i++)
        s_lutG[i] = tone_curve(i, 63, s_wb_g);
    ESP_LOGI(TAG, "Cam LUT: HILIGHT=%d%% WB R/G/B=%d/%d/%d%%  "
             "white→R%u G%u B%u",
             s_hilight, s_wb_r, s_wb_g, s_wb_b,
             s_lutR[31], s_lutG[63], s_lutB[31]);
}

static void rgb565_tone_map(uint8_t *buf, size_t len)
{
    uint16_t *p = (uint16_t *)(void *)buf;
    const size_t n = len >> 1;
    for (size_t i = 0; i < n; i++) {
        const uint16_t px = p[i];
        p[i] = ((uint16_t)s_lutR[(px >> 11) & 0x1F] << 11) |
               ((uint16_t)s_lutG[(px >>  5) & 0x3F] <<  5) |
                (uint16_t)s_lutB[ px         & 0x1F];
    }
}

/* ── 运行时调色（网页实时调用）──────────────────────────────────
 * 传 <0 的参数表示保持不变；其余钳到合理范围后重建 LUT。
 * 在 s_capture_mutex 内重建，避免与 tone_map 读 LUT 竞争。       */
void vision_manager_set_color(int wb_r, int wb_g, int wb_b, int hilight)
{
    if (wb_r    >= 0) s_wb_r    = wb_r    < 30 ? 30 : (wb_r    > 300 ? 300 : wb_r);
    if (wb_g    >= 0) s_wb_g    = wb_g    < 30 ? 30 : (wb_g    > 300 ? 300 : wb_g);
    if (wb_b    >= 0) s_wb_b    = wb_b    < 30 ? 30 : (wb_b    > 300 ? 300 : wb_b);
    if (hilight >= 0) s_hilight = hilight < 20 ? 20 : (hilight > 100 ? 100 : hilight);

    /* 注意：只有真正拿到锁才能 give，否则在另一任务（如推流编码）持锁时
     * give 一把本任务不持有的 mutex 会触发 FreeRTOS 的 priority-disinherit
     * 断言（configASSERT pxTCB==pxCurrentTCB）→ abort/panic → 蓝屏。
     * 超时拿不到锁时仍重建 LUT：只是按字节写三张小表，与 tone_map 读表
     * 竞争最多产生瞬时单像素色差，不会崩。 */
    bool locked = false;
    if (s_capture_mutex) {
        locked = (xSemaphoreTake(s_capture_mutex, pdMS_TO_TICKS(200)) == pdTRUE);
    }
    cam_build_lut();
    if (locked) xSemaphoreGive(s_capture_mutex);
}

void vision_manager_get_color(int *wb_r, int *wb_g, int *wb_b, int *hilight)
{
    if (wb_r)    *wb_r    = s_wb_r;
    if (wb_g)    *wb_g    = s_wb_g;
    if (wb_b)    *wb_b    = s_wb_b;
    if (hilight) *hilight = s_hilight;
}

/* ── 色彩参数持久化（NVS）：掉电不丢，开机自动恢复 ───────────────
 * 不在 set_color 里存（拖滑块会狂写 flash 伤寿命），改由调节窗关闭时
 * 调一次 vision_manager_save_color()。 */
#define CAMTUNE_NVS_NS "camtune"

static void cam_load_color_from_nvs(void)
{
    nvs_handle_t h;
    if (nvs_open(CAMTUNE_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;  /* 无存档→用默认 */
    int32_t v;
    if (nvs_get_i32(h, "r", &v) == ESP_OK) s_wb_r    = v;
    if (nvs_get_i32(h, "g", &v) == ESP_OK) s_wb_g    = v;
    if (nvs_get_i32(h, "b", &v) == ESP_OK) s_wb_b    = v;
    if (nvs_get_i32(h, "h", &v) == ESP_OK) s_hilight = v;
    nvs_close(h);
    ESP_LOGI(TAG, "Cam tune loaded from NVS: R/G/B/HI=%d/%d/%d/%d",
             s_wb_r, s_wb_g, s_wb_b, s_hilight);
}

void vision_manager_save_color(void)
{
    nvs_handle_t h;
    if (nvs_open(CAMTUNE_NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "Cam tune NVS open(write) failed");
        return;
    }
    nvs_set_i32(h, "r", s_wb_r);
    nvs_set_i32(h, "g", s_wb_g);
    nvs_set_i32(h, "b", s_wb_b);
    nvs_set_i32(h, "h", s_hilight);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "Cam tune saved to NVS: R/G/B/HI=%d/%d/%d/%d",
             s_wb_r, s_wb_g, s_wb_b, s_hilight);
}

/* ── 摄像头初始化（esp_video_init + V4L2 配置） ─────────────────── */
esp_err_t vision_manager_init(void)
{
    esp_err_t ret = ESP_OK;

    /* ── 1. esp_video 硬件初始化（MIPI CSI + SCCB I2C） ── */
    i2c_master_bus_handle_t shared_i2c = ui_manager_get_i2c_bus();
    esp_video_init_csi_config_t csi_cfg = {
        .sccb_config.freq = CFG_CAM_SCCB_I2C_FREQ,
        .reset_pin    = -1,
        .pwdn_pin     = -1,
        .dont_init_ldo = false,
    };
    if (shared_i2c != NULL) {
        /* 复用 UI 侧已创建的 I2C_NUM_0 总线（与 GT911 共享 GPIO7/8） */
        csi_cfg.sccb_config.init_sccb = false;
        csi_cfg.sccb_config.i2c_handle = shared_i2c;
        ESP_LOGI(TAG, "SCCB: reusing shared I2C bus from UI");
    } else {
        /* 回退：esp_video 自行创建 I2C 总线 */
        csi_cfg.sccb_config.init_sccb = true;
        csi_cfg.sccb_config.i2c_config.port    = CFG_CAM_SCCB_I2C_PORT;
        csi_cfg.sccb_config.i2c_config.scl_pin = CFG_CAM_SCCB_SCL_PIN;
        csi_cfg.sccb_config.i2c_config.sda_pin = CFG_CAM_SCCB_SDA_PIN;
    }
    esp_video_init_config_t video_cfg = {
        .csi = &csi_cfg,
    };
    uint32_t video_flags = ESP_VIDEO_INIT_FLAGS_MIPI_CSI | ESP_VIDEO_INIT_FLAGS_ISP;

    /* We only need the SC2336 capture path and ISP RGB output here.
     * JPEG snapshots/streaming use driver/jpeg_encode directly, so creating
     * the esp_video JPEG M2M node (/dev/video10) is unnecessary and can
     * collide with other registered video devices. */
    ESP_RETURN_ON_ERROR(esp_video_init_with_flags(&video_cfg, video_flags),
                        TAG, "esp_video_init_with_flags failed");

    /* ── 2. 打开 V4L2 设备 ── */
    s_fd = open(CAM_DEV_PATH, O_RDWR | O_NONBLOCK);
    if (s_fd < 0) {
        ESP_LOGE(TAG, "open %s failed: %s", CAM_DEV_PATH, strerror(errno));
        return ESP_FAIL;
    }

    /* ── 3. 查询能力 ── */
    struct v4l2_capability cap = {0};
    ESP_GOTO_ON_ERROR(xioctl(s_fd, VIDIOC_QUERYCAP, &cap) != 0 ? ESP_FAIL : ESP_OK,
                      err_close, TAG, "VIDIOC_QUERYCAP failed");
    ESP_LOGI(TAG, "Camera: %s (driver: %s)", cap.card, cap.driver);

    /* ── 4. 获取当前格式 ─────────────────────────────────────────
     * 画幅/FOV 由 sdkconfig 的 sc2336 默认格式决定（运行时 S_FMT 被
     * csi_video 驱动拒绝，故改在编译期选格式）：
     *   CONFIG_CAMERA_SC2336_MIPI_IF_FORMAT_INDEX_DEFAULT
     *     = 9  → RAW8 1280x720（大画幅，当前）
     *     = 11 → RAW8 1024x600（中心裁剪，FOV 小）              */
    struct v4l2_format fmt = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
    };
    ESP_GOTO_ON_ERROR(xioctl(s_fd, VIDIOC_G_FMT, &fmt) != 0 ? ESP_FAIL : ESP_OK,
                      err_close, TAG, "VIDIOC_G_FMT failed");
    s_fmt_width = fmt.fmt.pix.width;
    s_fmt_height = fmt.fmt.pix.height;
    s_fmt_pixelformat = fmt.fmt.pix.pixelformat;

    ESP_LOGI(TAG, "Format: %dx%d fmt=0x%08x size=%u%s",
             s_fmt_width, s_fmt_height, s_fmt_pixelformat,
             fmt.fmt.pix.sizeimage,
             (s_fmt_pixelformat == V4L2_PIX_FMT_RGB565) ? " RGB565" :
             (s_fmt_pixelformat == V4L2_PIX_FMT_SBGGR8) ? " RAW8" : "");

    /* ── 5. 请求 buffer（DMA 必须是内部 SRAM） ── */
    struct v4l2_requestbuffers req = {
        .count  = CAM_BUF_COUNT,
        .type   = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    ESP_GOTO_ON_ERROR(xioctl(s_fd, VIDIOC_REQBUFS, &req) != 0 ? ESP_FAIL : ESP_OK,
                      err_close, TAG, "VIDIOC_REQBUFS failed");

    /* ── 6. mmap 并入队 ── */
    for (uint32_t i = 0; i < req.count; i++) {
        struct v4l2_buffer buf = {
            .type   = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
            .index  = i,
        };
        ESP_GOTO_ON_ERROR(xioctl(s_fd, VIDIOC_QUERYBUF, &buf) != 0 ? ESP_FAIL : ESP_OK,
                          err_close, TAG, "VIDIOC_QUERYBUF[%lu] failed", i);

        s_buf[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                        MAP_SHARED, s_fd, buf.m.offset);
        if (s_buf[i] == MAP_FAILED) {
            ESP_LOGE(TAG, "mmap[%lu] failed", i);
            goto err_close;
        }

        ESP_GOTO_ON_ERROR(xioctl(s_fd, VIDIOC_QBUF, &buf) != 0 ? ESP_FAIL : ESP_OK,
                          err_close, TAG, "VIDIOC_QBUF[%lu] failed", i);
    }

    /* ── 7. 开始流 ── */
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ESP_GOTO_ON_ERROR(xioctl(s_fd, VIDIOC_STREAMON, &type) != 0 ? ESP_FAIL : ESP_OK,
                      err_close, TAG, "VIDIOC_STREAMON failed");
    s_streaming = true;
    s_capture_mutex = xSemaphoreCreateMutex();

    /* ── 8. 枚举驱动控件（调试用）+ 软件亮度说明 ─────────────────
     * SC2336 不暴露 V4L2_CID_BRIGHTNESS/GAIN，过曝改由帧后处理解决。
     * 每次启动打印一遍可用控件，便于判断驱动能力。               */
    {
#ifndef V4L2_CTRL_FLAG_NEXT_CTRL
#define V4L2_CTRL_FLAG_NEXT_CTRL  0x80000000U
#endif
        struct v4l2_queryctrl qc;
        memset(&qc, 0, sizeof(qc));
        qc.id = V4L2_CTRL_FLAG_NEXT_CTRL;
        ESP_LOGI(TAG, "V4L2 controls exposed by sc2336 driver:");
        while (xioctl(s_fd, VIDIOC_QUERYCTRL, &qc) == 0) {
            if (!(qc.flags & V4L2_CTRL_FLAG_DISABLED)) {
                struct v4l2_control vc = {.id = qc.id};
                xioctl(s_fd, VIDIOC_G_CTRL, &vc);
                ESP_LOGI(TAG, "  0x%08x [%-24s] min=%-5d max=%-5d def=%-5d cur=%d",
                         (unsigned int)qc.id, (const char *)qc.name,
                         qc.minimum, qc.maximum, qc.default_value, vc.value);
            }
            qc.id |= V4L2_CTRL_FLAG_NEXT_CTRL;
        }
        cam_load_color_from_nvs();  /* 有存档则覆盖 CFG 默认，掉电不丢 */
        cam_build_lut();   /* 预计算 高光+白平衡 LUT（运行时可经网页/屏上改） */
    }

    ESP_LOGI(TAG, "Camera init OK — SC2336 %dx%d streaming "
             "(fmt=0x%08x)", s_fmt_width, s_fmt_height, s_fmt_pixelformat);
    (void)ret;  /* used by ESP_GOTO_ON_ERROR macro only in error path */
    return ESP_OK;

err_close:
    close(s_fd);
    s_fd = -1;
    return ESP_FAIL;
}

/* ── 获取当前帧格式 ─────────────────────────────────────────────── */
void vision_manager_get_frame_info(uint32_t *width, uint32_t *height,
                                    uint32_t *pixel_format)
{
    if (width) *width = s_fmt_width;
    if (height) *height = s_fmt_height;
    if (pixel_format) *pixel_format = s_fmt_pixelformat;
}

/* ── 当前帧是否为 RGB565 ───────────────────────────────────────── */
bool vision_manager_is_rgb565(void)
{
    return s_fmt_pixelformat == V4L2_PIX_FMT_RGB565;
}

static int s_pending_qbuf = -1;  /* buffer index pending QBUF */

/* ── 捕获一帧（RGB565 或 RAW，取决于传感器 ISP 配置） ────────────── */
/* 注意：调用方使用完 out_data 后必须调用 vision_buffer_release() 归还 */
esp_err_t vision_manager_capture_frame(uint8_t **out_data, size_t *out_len,
                                       uint32_t timeout_ms)
{
    if (!s_streaming || s_fd < 0) {
        return ESP_ERR_INVALID_STATE;
    }

    /* 加锁防止与 vision_task 抢占 V4L2 buffer。
     * 必须检查返回值：拿不到锁就直接返回，绝不往下走也绝不 give——
     * 否则后续 vision_buffer_release()/错误分支会 give 一把本任务不持有的
     * mutex，触发 priority-disinherit 断言 → panic（同 set_color 的蓝屏）。 */
    if (s_capture_mutex) {
        if (xSemaphoreTake(s_capture_mutex, pdMS_TO_TICKS(timeout_ms + 100)) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
    }

    /* 归还上一帧的 buffer */
    if (s_pending_qbuf >= 0) {
        struct v4l2_buffer prev = {
            .type   = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
            .index  = s_pending_qbuf,
        };
        xioctl(s_fd, VIDIOC_QBUF, &prev);
        s_pending_qbuf = -1;
    }

    struct v4l2_buffer buf = {
        .type   = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };

    /* 非阻塞轮询 */
    TickType_t start = xTaskGetTickCount();
    int ret;
    while (1) {
        ret = xioctl(s_fd, VIDIOC_DQBUF, &buf);
        if (ret == 0) break;
        if (errno != EAGAIN) {
            ESP_LOGW(TAG, "DQBUF error: %s", strerror(errno));
            if (s_capture_mutex) xSemaphoreGive(s_capture_mutex);
            return ESP_FAIL;
        }
        if ((xTaskGetTickCount() - start) * portTICK_PERIOD_MS > timeout_ms) {
            if (s_capture_mutex) xSemaphoreGive(s_capture_mutex);
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(1);
    }

    *out_data = s_buf[buf.index];
    *out_len  = buf.bytesused;
    s_pending_qbuf = buf.index;  /* 延迟归还：等调用方用完再 QBUF */

    /* 注意：不再在此对整张 1.8MP 做 tone-map（每帧全画幅 LUT 是屏显掉帧的
     * 大头）。改为各消费者按需处理：
     *   - 屏显：vision_manager_downscale_tonemap_rgb565() 降采样时一遍过；
     *   - 网页/快照：capture_jpeg() 编码前对整帧处理；
     *   - VLM：vlm_task 抓帧后处理。
     * 这样热路径（20fps 屏显）只在 640x360 小图上跑 LUT，省 4 倍。 */
    return ESP_OK;
}

/* 归还上一帧的 DMA 缓冲区（同时释放互斥锁） */
void vision_buffer_release(void)
{
    if (s_pending_qbuf >= 0) {
        struct v4l2_buffer prev = {
            .type   = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
            .index  = s_pending_qbuf,
        };
        xioctl(s_fd, VIDIOC_QBUF, &prev);
        s_pending_qbuf = -1;
    }
    if (s_capture_mutex) xSemaphoreGive(s_capture_mutex);
}

/* ── JPEG 硬件编码：RGB565 → JPEG（ESP32-P4 HW encoder） ─────────── */
/* 常驻 JPEG 编码器引擎：所有调用都在 s_capture_mutex 内串行（vlm_task /
 * capture_jpeg 都先 capture_frame 拿锁、用完才 release），故复用单个引擎
 * 安全。避免每帧 new/del engine 的 DMA 分配开销——网页流流畅度的大头。 */
static jpeg_encoder_handle_t s_jpeg_encoder = NULL;

static esp_err_t jpeg_encode_rgb565(const uint8_t *rgb565,
                                     uint32_t w, uint32_t h, uint8_t quality,
                                     uint8_t **jpeg_out, size_t *jpeg_len)
{
    *jpeg_out = NULL;
    *jpeg_len = 0;

    esp_err_t ret;
    if (s_jpeg_encoder == NULL) {
        jpeg_encode_engine_cfg_t eng_cfg = { .timeout_ms = 5000 };
        ret = jpeg_new_encoder_engine(&eng_cfg, &s_jpeg_encoder);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "JPEG encoder engine create failed: %d", ret);
            s_jpeg_encoder = NULL;
            return ret;
        }
    }

    jpeg_encode_cfg_t enc_cfg = {
        .width         = w,
        .height        = h,
        .src_type      = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample    = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = quality,
    };

    /* 输出缓冲估算：RGB565 大小 × 0.75 足够覆盖 JPEG 压缩 */
    uint32_t est_size = w * h * 2 * 3 / 4;
    jpeg_encode_memory_alloc_cfg_t mem_cfg = {
        .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER,
    };
    size_t out_buf_alloc = 0;
    uint8_t *out_buf = (uint8_t *)jpeg_alloc_encoder_mem(est_size, &mem_cfg, &out_buf_alloc);
    if (!out_buf) {
        ESP_LOGE(TAG, "JPEG output buffer alloc failed");
        return ESP_ERR_NO_MEM;
    }

    uint32_t actual_out = 0;
    ret = jpeg_encoder_process(s_jpeg_encoder, &enc_cfg, rgb565, w * h * 2,
                               out_buf, out_buf_alloc, &actual_out);
    /* 引擎常驻，不在这里删除 */

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "JPEG encode failed: %d", ret);
        free(out_buf);
        return ret;
    }

    *jpeg_out = out_buf;
    *jpeg_len = actual_out;
    ESP_LOGD(TAG, "JPEG encoded: %lux%lu quality=%u → %lu bytes (%.1f%%)",
             (unsigned long)w, (unsigned long)h, quality,
             (unsigned long)actual_out,
             actual_out * 100.0f / (w * h * 2));
    return ESP_OK;
}

/* ── 抓一帧并硬件编码为 JPEG（供 MJPEG 网页流 / 快照） ────────────
 * 成功时 *jpeg_out 为分配好的缓冲，调用方用完后必须 free()。
 * 内部已 capture_frame + vision_buffer_release，对外只给 JPEG。   */
esp_err_t vision_manager_capture_jpeg(uint8_t **jpeg_out, size_t *jpeg_len,
                                      uint8_t quality)
{
    *jpeg_out = NULL;
    *jpeg_len = 0;

    uint8_t *raw = NULL;
    size_t raw_len = 0;
    esp_err_t ret = vision_manager_capture_frame(&raw, &raw_len, 500);
    if (ret != ESP_OK) return ret;

    if (s_fmt_pixelformat != V4L2_PIX_FMT_RGB565 || raw_len == 0) {
        vision_buffer_release();
        return ESP_ERR_NOT_SUPPORTED;   /* RAW 帧无法直接 JPEG */
    }

    /* tone-map（白平衡+高光）：capture_frame 已不再做，网页/快照在编码前
     * 对整帧处理，保证网页颜色与屏显一致。仍在持锁期间，LUT 读取安全。 */
    rgb565_tone_map(raw, raw_len);

    ret = jpeg_encode_rgb565(raw, s_fmt_width, s_fmt_height, quality,
                             jpeg_out, jpeg_len);
    vision_buffer_release();   /* 编码已拷出像素，尽早归还 DMA buffer */
    return ret;
}

/* ── RGB565 最近邻缩图（用于减小 VLM 上传数据量） ── */
static void rgb565_downscale(const uint8_t *src, uint32_t sw, uint32_t sh,
                              uint8_t *dst, uint32_t dw, uint32_t dh)
{
    for (uint32_t dy = 0; dy < dh; dy++) {
        uint32_t sy = dy * sh / dh;
        const uint16_t *srow = (const uint16_t *)(src + sy * sw * 2);
        uint16_t *drow = (uint16_t *)(dst + dy * dw * 2);
        for (uint32_t dx = 0; dx < dw; dx++) {
            uint32_t sx = dx * sw / dw;
            drow[dx] = srow[sx];
        }
    }
}

/* ── 公开降采样接口（屏显路径用：先缩到显示窗大小再交 LVGL，避免
 *    LVGL 每帧软件缩放整张 1.8MP 图导致掉帧）── */
void vision_manager_downscale_rgb565(const uint8_t *src, uint32_t sw, uint32_t sh,
                                     uint8_t *dst, uint32_t dw, uint32_t dh)
{
    rgb565_downscale(src, sw, sh, dst, dw, dh);
}

/* ── 屏显专用：盒式均值降采样 + tone-map 融合（一遍过）────────────
 * 对每个目标像素，取其对应源块做通道均值（抗锯齿，比最近邻清晰得多），
 * 再查 LUT（白平衡+高光）打包。读源约一遍、只在 dw*dh 小图上查表，
 * 比"整帧 tone-map + 最近邻降采样（两遍多）"更快且画质更好。
 * 必须在持 s_capture_mutex 期间调用（与 set_color 重建 LUT 互斥）。 */
void vision_manager_downscale_tonemap_rgb565(const uint8_t *src, uint32_t sw, uint32_t sh,
                                             uint8_t *dst, uint32_t dw, uint32_t dh)
{
    const uint16_t *s = (const uint16_t *)(const void *)src;
    uint16_t       *d = (uint16_t *)(void *)dst;
    if (dw == 0 || dh == 0) return;

    for (uint32_t dy = 0; dy < dh; dy++) {
        uint32_t sy0 = dy * sh / dh;
        uint32_t sy1 = (dy + 1) * sh / dh;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (uint32_t dx = 0; dx < dw; dx++) {
            uint32_t sx0 = dx * sw / dw;
            uint32_t sx1 = (dx + 1) * sw / dw;
            if (sx1 <= sx0) sx1 = sx0 + 1;

            uint32_t r = 0, g = 0, b = 0, cnt = 0;
            for (uint32_t y = sy0; y < sy1; y++) {
                const uint16_t *row = s + (size_t)y * sw;
                for (uint32_t x = sx0; x < sx1; x++) {
                    const uint16_t px = row[x];
                    r += (px >> 11) & 0x1F;
                    g += (px >>  5) & 0x3F;
                    b +=  px        & 0x1F;
                    cnt++;
                }
            }
            r /= cnt; g /= cnt; b /= cnt;
            d[(size_t)dy * dw + dx] =
                ((uint16_t)s_lutR[r] << 11) |
                ((uint16_t)s_lutG[g] <<  5) |
                 (uint16_t)s_lutB[b];
        }
    }
}

/* ── 屏显快路径：最近邻降采样 + tone-map（只读 dw*dh 个源像素）────────
 * 与盒式均值版相比放弃抗锯齿，但读取量从“整张源图”降到“输出像素数”，
 * 高分辨率源(1280x720)下快数倍，让屏显能跑更高帧率不卡。屏显画质要求
 * 低，最近邻足够；VLM 走全高清独立路径，不受影响。
 * 必须在持 s_capture_mutex 期间调用（与 set_color 重建 LUT 互斥）。 */
void vision_manager_downscale_nearest_tonemap_rgb565(const uint8_t *src, uint32_t sw, uint32_t sh,
                                                     uint8_t *dst, uint32_t dw, uint32_t dh)
{
    const uint16_t *s = (const uint16_t *)(const void *)src;
    uint16_t       *d = (uint16_t *)(void *)dst;
    if (dw == 0 || dh == 0) return;

    for (uint32_t dy = 0; dy < dh; dy++) {
        const uint16_t *srow = s + (size_t)(dy * sh / dh) * sw;
        uint16_t       *drow = d + (size_t)dy * dw;
        for (uint32_t dx = 0; dx < dw; dx++) {
            const uint16_t px = srow[dx * sw / dw];
            drow[dx] = ((uint16_t)s_lutR[(px >> 11) & 0x1F] << 11) |
                       ((uint16_t)s_lutG[(px >>  5) & 0x3F] <<  5) |
                        (uint16_t)s_lutB[ px        & 0x1F];
        }
    }
}

/* ── VLM 场景分析回调上下文 ── */
typedef struct {
    vision_vlm_cb_t user_cb;
    char            prompt[256];
} vlm_ctx_t;

/* ── VLM 异步任务：抓帧 → JPEG 压缩 → 调 LLM 视觉 API ── */
static void vlm_task(void *arg)
{
    vlm_ctx_t *ctx = (vlm_ctx_t *)arg;
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    uint8_t *jpeg = NULL;
    size_t jpeg_len = 0;

    /* 1. 抓帧（不更新 UI，保留上一次结果直到新数据到达） */
    esp_err_t ret = vision_manager_capture_frame(&raw, &raw_len, 500);
    if (ret != ESP_OK) {
        ui_manager_show_llm_suggestion("VLM: 摄像头抓帧失败");
        if (ctx->user_cb) ctx->user_cb(ret, NULL);
        free(ctx);
        vTaskDelete(NULL);
        return;
    }

    /* tone-map（白平衡+高光）：capture_frame 已不再做，VLM 自己补上，
     * 保证上传给模型的图与屏显色彩一致。仍在持锁期间，LUT 读取安全。 */
    if (raw_len > 0) rgb565_tone_map(raw, raw_len);

    uint32_t cam_w = 0, cam_h = 0, cam_fmt = 0;
    vision_manager_get_frame_info(&cam_w, &cam_h, &cam_fmt);
    if (cam_fmt == 0) { cam_w = 1024; cam_h = 600; }

    /* 2. 降采样：VLM 不需要全高清，640x360 足够识别火/烟/人。
     *    图片体积降 ~70%，避免撑爆 SDIO 内存池导致 WiFi 丢包。 */
    uint32_t vlm_w = cam_w / 2;   /* 1280→640 或 1024→512 */
    uint32_t vlm_h = cam_h / 2;   /* 720→360  或 600→300  */
    uint8_t *scaled = malloc(vlm_w * vlm_h * 2);
    if (scaled) {
        rgb565_downscale(raw, cam_w, cam_h, scaled, vlm_w, vlm_h);
    }
    vision_buffer_release();  /* 归还 DMA buffer，尽早释放相机 */

    /* 3. JPEG 压缩：低分辨率 + 低质量，单张 ~6-10KB（原来 ~35KB）。
     *    SDIO C6 内存池有限，大图会触发 OOM → WiFi 丢包 → TTS 哑巴。 */
    ret = jpeg_encode_rgb565(scaled ? scaled : raw,
                             scaled ? vlm_w : cam_w,
                             scaled ? vlm_h : cam_h,
                             50, &jpeg, &jpeg_len);
    free(scaled);

    if (ret != ESP_OK || !jpeg || jpeg_len == 0) {
        ui_manager_show_llm_suggestion("VLM: JPEG 编码失败");
        if (ctx->user_cb) ctx->user_cb(ESP_FAIL, NULL);
        free(ctx);
        vTaskDelete(NULL);
        return;
    }

    /* 4. 巡检快照回调（网页图片上传） */
    if (s_snap_cb) s_snap_cb(jpeg, jpeg_len);

    /* 5. 异步发送到豆包 VLM（llm_client 内部起任务并复制 JPEG） */
    ret = llm_client_analyze_image_async(jpeg, jpeg_len, ctx->prompt, ctx->user_cb);
    free(jpeg); /* llm_client 已复制 */

    if (ret != ESP_OK) {
        ui_manager_show_llm_suggestion("VLM: API 请求发送失败");
        if (ctx->user_cb) ctx->user_cb(ret, NULL);
    }

    free(ctx);
    vTaskDelete(NULL);
}

/* ── VLM 场景分析（抓帧 + JPEG 编码 + 云端 VLM 调用） ────────────── */
esp_err_t vision_manager_analyze_scene(const char *prompt, vision_vlm_cb_t cb)
{
    if (!s_streaming) {
        ESP_LOGW(TAG, "Camera not streaming — cannot analyze");
        return ESP_ERR_INVALID_STATE;
    }

    vlm_ctx_t *ctx = calloc(1, sizeof(vlm_ctx_t));
    if (!ctx) return ESP_ERR_NO_MEM;

    ctx->user_cb = cb;
    if (prompt) {
        strncpy(ctx->prompt, prompt, sizeof(ctx->prompt) - 1);
    }

    if (xTaskCreate(vlm_task, "vlm_task", 10240, ctx, 4, NULL) != pdPASS) {
        free(ctx);
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* ── 处理一帧：当前仅转发图像，正式人脸后端在 face_recognizer 中 ── */
void vision_manager_process_frame(void)
{
    uint8_t *data = NULL;
    size_t len = 0;

    if (vision_manager_capture_frame(&data, &len, 100) != ESP_OK) {
        return;
    }

    if (s_face_cb) {
        s_face_cb(false, NULL, data, len);
    }
}

/* ── 人脸回调注册 ───────────────────────────────────────────────── */
void vision_manager_register_face_cb(vision_face_cb_t cb)
{
    s_face_cb = cb;
}

/* ── 兼容接口：当前工程的人脸库由 ESP-WHO face_recognizer 管理 ─── */
int vision_manager_get_enrolled_count(void) { return 0; }

esp_err_t vision_manager_enroll_face(const char *name)
{
    ESP_LOGW(TAG, "vision_manager enroll ignored; use face_recognizer: %s", name ? name : "");
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t vision_manager_delete_face(const char *name)
{
    ESP_LOGW(TAG, "vision_manager delete ignored; use face_recognizer: %s", name ? name : "");
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t vision_manager_face_verify_once(void)
{
    ESP_LOGW(TAG, "Local face backend is not wired yet");
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t vision_manager_face_register(const char *name)
{
    ESP_LOGW(TAG, "Local face register not supported yet: %s", name ? name : "");
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t vision_manager_face_delete(const char *name)
{
    ESP_LOGW(TAG, "Local face delete not supported yet: %s", name ? name : "");
    return ESP_ERR_NOT_SUPPORTED;
}

int vision_manager_face_count(void)
{
    return 0;
}
