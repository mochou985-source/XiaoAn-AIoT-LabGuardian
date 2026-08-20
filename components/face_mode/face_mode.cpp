#include "face_mode.h"

#include <string>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"
#include "ui_manager.h"
#include "who_cam.hpp"

static const char *TAG = "FACE_MODE";
static constexpr uint16_t kPreviewW = 426;
static constexpr uint16_t kPreviewH = 240;
static constexpr TickType_t kLoopDelay = pdMS_TO_TICKS(60);
static constexpr TickType_t kDetectInterval = pdMS_TO_TICKS(900);

static uint8_t *s_preview_buf = nullptr;
static who::cam::WhoP4Cam *s_cam = nullptr;
static HumanFaceDetect *s_detector = nullptr;
static HumanFaceRecognizer *s_recognizer = nullptr;

static esp_err_t mount_spiffs(void)
{
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 4,
        .format_if_mount_failed = true,
    };
    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(ret));
        return ret;
    }

    size_t total = 0;
    size_t used = 0;
    ret = esp_spiffs_info("storage", &total, &used);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "SPIFFS storage mounted: total=%u used=%u", (unsigned)total, (unsigned)used);
    }
    return ESP_OK;
}

static void downscale_rgb565_nearest(const uint8_t *src,
                                     uint32_t sw,
                                     uint32_t sh,
                                     uint8_t *dst,
                                     uint32_t dw,
                                     uint32_t dh)
{
    const uint16_t *s = (const uint16_t *)(const void *)src;
    uint16_t *d = (uint16_t *)(void *)dst;
    for (uint32_t dy = 0; dy < dh; ++dy) {
        const uint16_t *srow = s + (size_t)(dy * sh / dh) * sw;
        uint16_t *drow = d + (size_t)dy * dw;
        for (uint32_t dx = 0; dx < dw; ++dx) {
            drow[dx] = srow[dx * sw / dw];
        }
    }
}

static void face_loop_task(void *arg)
{
    (void)arg;

    TickType_t last_detect = 0;
    while (true) {
        auto *fb = s_cam ? s_cam->cam_fb_get() : nullptr;
        if (!fb || !fb->buf || fb->len == 0) {
            vTaskDelay(kLoopDelay);
            continue;
        }

        downscale_rgb565_nearest((const uint8_t *)fb->buf, fb->width, fb->height,
                                 s_preview_buf, kPreviewW, kPreviewH);
        ui_manager_update_camera_image(kPreviewW, kPreviewH, s_preview_buf, kPreviewW * kPreviewH * 2);

        TickType_t now = xTaskGetTickCount();
        if ((now - last_detect) >= kDetectInterval) {
            dl::image::img_t img = static_cast<dl::image::img_t>(*fb);
            auto &det_res = s_detector->run(img);
            if (det_res.empty()) {
                ESP_LOGI(TAG, "Face result: who? (detect=0)");
                ui_manager_show_face_result(false, "未检测到人脸");
            } else {
                ESP_LOGI(TAG, "Face detect hit: count=%u", (unsigned)det_res.size());
                auto rec = s_recognizer->recognize(img, det_res);
                if (rec.empty()) {
                    ui_manager_show_face_result(false, "陌生人");
                    ESP_LOGI(TAG, "Face detected but no enrolled match");
                } else {
                    char text[48];
                    snprintf(text, sizeof(text), "id:%u sim:%.2f", rec[0].id, rec[0].similarity);
                    ui_manager_show_face_result(true, text);
                    ESP_LOGI(TAG, "Face match: %s", text);
                }
            }
            last_detect = now;
        }

        s_cam->cam_fb_return(fb);
        vTaskDelay(kLoopDelay);
    }
}

extern "C" void face_mode_start(void)
{
    ESP_LOGI(TAG, "Starting face mode on P4 built-in camera via WhoP4Cam");

    ESP_ERROR_CHECK(ui_manager_init());
    ESP_ERROR_CHECK(mount_spiffs());

    s_preview_buf = static_cast<uint8_t *>(
        heap_caps_malloc(kPreviewW * kPreviewH * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!s_preview_buf) {
        ESP_LOGE(TAG, "Preview buffer alloc failed");
        return;
    }

    s_cam = new who::cam::WhoP4Cam(V4L2_PIX_FMT_RGB565, 6);
    ESP_LOGI(TAG, "WhoP4Cam ready: %ux%u", s_cam->get_fb_width(), s_cam->get_fb_height());

    char db_path[64];
    snprintf(db_path, sizeof(db_path), "/spiffs/face.db");
    s_detector = new HumanFaceDetect(HumanFaceDetect::MSRMNP_S8_V1, false);
    s_detector->set_score_thr(0.35f, 0);
    s_detector->set_score_thr(0.35f, 1);
    s_detector->set_nms_thr(0.45f, 0);
    s_detector->set_nms_thr(0.45f, 1);
    s_recognizer = new HumanFaceRecognizer(db_path);

    xTaskCreatePinnedToCore(face_loop_task, "face_loop", 8192, nullptr, 3, nullptr, 0);

    ui_manager_show_alert(UI_ALERT_NONE, "Face mode ready");
    ui_manager_show_face_toast("Local face detection started");
}
