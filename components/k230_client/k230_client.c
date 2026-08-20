/*
 * k230_client.c - K230 patrol/image bridge for LabGuardian
 *
 * Transport:
 *   USB CDC-ACM on ESP32-P4 USB Host port only.
 *
 * Image protocol:
 *   CanMV keeps the LCD preview local and periodically emits one JPEG over
 *   the USB CDC console as K230_IMG_* base64 lines.  P4 parses the text stream
 *   and caches the latest complete JPEG.  This avoids USBDBG attach commands,
 *   which interrupt /sdcard/main.py on older CanMV K230 firmware.
 */

#include "k230_client.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "mbedtls/base64.h"
#include "usb/usb_host.h"
#include "usb/cdc_acm_host.h"

static const char *TAG = "K230";

#define K230_LINE_BUF            1024
#define K230_MAX_JPEG_SIZE       (512 * 1024)
#define K230_USB_IN_BUF          4096
#define K230_USB_OUT_BUF         2048
#define K230_USB_OPEN_TIMEOUT_MS 1500
#define K230_USB_TX_TIMEOUT_MS   1500
#define K230_USB_RX_CHUNK        256
#define K230_USB_RX_QUEUE_DEPTH  96
#define K230_CDC_IMAGE_TTL_MS    25000
#define K230_CDC_CAPTURE_WAIT_MS 14000

/* Official CanMV/OpenMV USBDBG protocol (see CanMV VS Code backend). */
#define USBDBG_PREFIX            0x30
#define USBDBG_SCRIPT_EXEC       0x05
#define USBDBG_FB_ENABLE         0x0D
#define USBDBG_FRAME_SIZE        0x81
#define USBDBG_FRAME_DUMP        0x82
#define USBDBG_QUERY_STATUS      0x8D
#define USBDBG_STATUS_MAGIC      0xFFEEBBAAu
#define USBDBG_REPLY_TIMEOUT_MS  2000
#define USBDBG_FRAME_TIMEOUT_MS  8000
#define USBDBG_SYNC_MAX_DISCARD  (512 * 1024)

/* A valid 800x480 camera JPEG from CanMV is normally far larger than this.
 * The observed all-black USBDBG framebuffer was 480x800 and only 6627 bytes:
 * syntactically a JPEG, but not a useful evidence frame.  Rejecting very small
 * large-frame JPEGs prevents the web console and VLM from accepting a black
 * placeholder while the K230 script is still publishing its first real frame. */
#define K230_MIN_LARGE_FRAME_JPEG 9000
#define K230_MIN_MEDIUM_FRAME_JPEG 6000

static bool usbdbg_frame_info_valid(uint32_t width, uint32_t height,
                                    uint32_t jpeg_size)
{
    if (width == 0 || width > 4096 || height == 0 || height > 4096) {
        return false;
    }
    if (jpeg_size <= 100 || jpeg_size > K230_MAX_JPEG_SIZE) {
        return false;
    }
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels >= 300000 && jpeg_size < K230_MIN_LARGE_FRAME_JPEG) {
        return false;
    }
    if (pixels >= 200000 && jpeg_size < K230_MIN_MEDIUM_FRAME_JPEG) {
        return false;
    }
    return true;
}

typedef struct {
    uint16_t len;
    uint8_t data[K230_USB_RX_CHUNK];
} k230_usb_rx_chunk_t;

static volatile bool s_patrol_ready = false;

static SemaphoreHandle_t s_rx_lock = NULL;
static SemaphoreHandle_t s_tx_lock = NULL;
static QueueHandle_t s_usb_rx_queue = NULL;
static volatile bool s_usb_rx_overflow = false;

/* USBDBG commands are request/response transactions over the same CDC port.
 * The RX callback still only enqueues short chunks; the worker copies a raw
 * response into the caller-owned buffer and signals completion. */
static SemaphoreHandle_t s_usbdbg_lock = NULL;
static SemaphoreHandle_t s_usbdbg_done = NULL;
static portMUX_TYPE s_usbdbg_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_usbdbg_rx_active = false;
static uint8_t *s_usbdbg_rx_buf = NULL;
static size_t s_usbdbg_rx_expected = 0;
static size_t s_usbdbg_rx_received = 0;
static esp_err_t s_usbdbg_rx_err = ESP_FAIL;
static bool s_usbdbg_sync_mode = false;
static uint8_t s_usbdbg_sync_window[4] = {0};
static size_t s_usbdbg_sync_window_len = 0;
static size_t s_usbdbg_sync_discarded = 0;

static cdc_acm_dev_hdl_t s_usb_dev = NULL;
static volatile bool s_usb_connected = false;
static cdc_acm_dev_hdl_t s_usb_opening_dev = NULL;
static cdc_acm_dev_hdl_t s_usb_close_pending = NULL;
/* Only usb_connect_task may close a CDC handle.  The event callback uses this
 * marker to avoid scheduling the same handle again when close itself drains a
 * pending disconnect event. */
static cdc_acm_dev_hdl_t s_usb_closing_dev = NULL;
static volatile bool s_usb_opening_disconnected = false;
/* A failed CDC IN transfer is not resubmitted by usb_host_cdc_acm 2.4.0.
 * The device can therefore remain enumerated while RX is permanently dead.
 * The callback only raises this flag; the connect task performs the blocking
 * close/reopen outside USB callback context. */
static volatile bool s_usb_recover_requested = false;
static volatile uint32_t s_usb_recovery_streak = 0;
static volatile bool s_canmv_script_managed = false;
static volatile uint32_t s_usb_disconnect_generation = 0;
static portMUX_TYPE s_usb_dev_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_usb_install_attempted = false;

static char s_usb_line_buf[K230_LINE_BUF];
static int s_usb_line_pos = 0;

static SemaphoreHandle_t s_cdc_img_lock = NULL;
static SemaphoreHandle_t s_cdc_img_done = NULL;
static char *s_cdc_b64_buf = NULL;
static size_t s_cdc_b64_expected = 0;
static size_t s_cdc_b64_received = 0;
static size_t s_cdc_jpeg_expected = 0;
static bool s_cdc_img_receiving = false;
static uint8_t *s_latest_cdc_jpeg = NULL;
static size_t s_latest_cdc_jpeg_len = 0;
static int64_t s_latest_cdc_jpeg_us = 0;
static uint32_t s_latest_cdc_seq = 0;
static k230_image_cb_t s_image_cb = NULL;

static void handle_line(const char *line);

void k230_client_set_image_callback(k230_image_cb_t cb)
{
    s_image_cb = cb;
}

static void *k230_alloc_image_buf(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_malloc(size, MALLOC_CAP_8BIT);
    return p;
}

static void cdc_image_reset_locked(void)
{
    if (s_cdc_b64_buf) {
        free(s_cdc_b64_buf);
        s_cdc_b64_buf = NULL;
    }
    s_cdc_b64_expected = 0;
    s_cdc_b64_received = 0;
    s_cdc_jpeg_expected = 0;
    s_cdc_img_receiving = false;
}

static bool cdc_image_take_latest(uint8_t **jpeg_out, size_t *jpeg_len,
                                  bool allow_stale)
{
    if (!jpeg_out || !jpeg_len || !s_cdc_img_lock) return false;
    bool ok = false;
    int64_t now_us = esp_timer_get_time();

    xSemaphoreTake(s_cdc_img_lock, portMAX_DELAY);
    if (s_latest_cdc_jpeg && s_latest_cdc_jpeg_len > 512 &&
        (allow_stale ||
         (now_us - s_latest_cdc_jpeg_us) <=
             (int64_t)K230_CDC_IMAGE_TTL_MS * 1000LL)) {
        uint8_t *copy = k230_alloc_image_buf(s_latest_cdc_jpeg_len);
        if (copy) {
            memcpy(copy, s_latest_cdc_jpeg, s_latest_cdc_jpeg_len);
            *jpeg_out = copy;
            *jpeg_len = s_latest_cdc_jpeg_len;
            ok = true;
        }
    }
    xSemaphoreGive(s_cdc_img_lock);
    return ok;
}

static uint32_t cdc_image_seq_snapshot(void)
{
    if (!s_cdc_img_lock) return 0;

    xSemaphoreTake(s_cdc_img_lock, portMAX_DELAY);
    uint32_t seq = s_latest_cdc_seq;
    xSemaphoreGive(s_cdc_img_lock);
    return seq;
}

static bool cdc_image_take_after_seq(uint32_t baseline_seq,
                                     uint8_t **jpeg_out, size_t *jpeg_len)
{
    if (!jpeg_out || !jpeg_len || !s_cdc_img_lock) return false;
    bool ok = false;

    xSemaphoreTake(s_cdc_img_lock, portMAX_DELAY);
    /* The sequence advances only after a complete, validated JPEG replaces
     * the cache.  Comparing it with the invocation snapshot therefore
     * rejects every pre-existing cached frame, regardless of its TTL. */
    if (s_latest_cdc_seq != baseline_seq &&
        s_latest_cdc_jpeg && s_latest_cdc_jpeg_len > 512) {
        uint8_t *copy = k230_alloc_image_buf(s_latest_cdc_jpeg_len);
        if (copy) {
            memcpy(copy, s_latest_cdc_jpeg, s_latest_cdc_jpeg_len);
            *jpeg_out = copy;
            *jpeg_len = s_latest_cdc_jpeg_len;
            ok = true;
        }
    }
    xSemaphoreGive(s_cdc_img_lock);
    return ok;
}

static bool handle_cdc_image_line_locked(const char *line)
{
    if (strncmp(line, "K230_IMG_BEGIN:", 15) == 0) {
        unsigned jpeg_len = 0;
        unsigned b64_len = 0;
        if (sscanf(line + 15, "%u:%u", &jpeg_len, &b64_len) != 2 ||
            jpeg_len < 512 || jpeg_len > K230_MAX_JPEG_SIZE ||
            b64_len < 8 || b64_len > ((K230_MAX_JPEG_SIZE + 2) / 3) * 4 + 8) {
            ESP_LOGW(TAG, "Bad K230 image header: %s", line);
            cdc_image_reset_locked();
            return true;
        }

        cdc_image_reset_locked();
        s_cdc_b64_buf = k230_alloc_image_buf((size_t)b64_len + 1);
        if (!s_cdc_b64_buf) {
            ESP_LOGE(TAG, "No memory for K230 base64 image (%u bytes)",
                     b64_len);
            return true;
        }
        s_cdc_jpeg_expected = jpeg_len;
        s_cdc_b64_expected = b64_len;
        s_cdc_b64_received = 0;
        s_cdc_img_receiving = true;
        return true;
    }

    if (strncmp(line, "K230_IMG_DATA:", 14) == 0) {
        if (!s_cdc_img_receiving || !s_cdc_b64_buf) return true;
        const char *data = line + 14;
        size_t len = strlen(data);
        if (s_cdc_b64_received + len > s_cdc_b64_expected) {
            ESP_LOGW(TAG, "K230 image base64 overflow; drop frame");
            cdc_image_reset_locked();
            return true;
        }
        memcpy(s_cdc_b64_buf + s_cdc_b64_received, data, len);
        s_cdc_b64_received += len;
        return true;
    }

    if (strcmp(line, "K230_IMG_END") == 0) {
        if (!s_cdc_img_receiving || !s_cdc_b64_buf) return true;
        if (s_cdc_b64_received != s_cdc_b64_expected) {
            ESP_LOGW(TAG, "K230 image incomplete b64=%u/%u",
                     (unsigned)s_cdc_b64_received,
                     (unsigned)s_cdc_b64_expected);
            cdc_image_reset_locked();
            return true;
        }

        s_cdc_b64_buf[s_cdc_b64_received] = '\0';
        uint8_t *jpeg = k230_alloc_image_buf(s_cdc_jpeg_expected);
        if (!jpeg) {
            ESP_LOGE(TAG, "No memory for decoded K230 JPEG (%u bytes)",
                     (unsigned)s_cdc_jpeg_expected);
            cdc_image_reset_locked();
            return true;
        }

        size_t decoded = 0;
        int br = mbedtls_base64_decode(jpeg, s_cdc_jpeg_expected, &decoded,
                                       (const unsigned char *)s_cdc_b64_buf,
                                       s_cdc_b64_received);
        if (br != 0 || decoded != s_cdc_jpeg_expected ||
            decoded < 512 || jpeg[0] != 0xFF || jpeg[1] != 0xD8 ||
            jpeg[decoded - 2] != 0xFF || jpeg[decoded - 1] != 0xD9) {
            ESP_LOGW(TAG, "K230 image decode failed br=%d len=%u/%u",
                     br, (unsigned)decoded,
                     (unsigned)s_cdc_jpeg_expected);
            free(jpeg);
            cdc_image_reset_locked();
            return true;
        }

        if (s_latest_cdc_jpeg) free(s_latest_cdc_jpeg);
        s_latest_cdc_jpeg = jpeg;
        s_latest_cdc_jpeg_len = decoded;
        s_latest_cdc_jpeg_us = esp_timer_get_time();
        s_latest_cdc_seq++;
        ESP_LOGI(TAG, "K230 CDC image received: seq=%u len=%u",
                 (unsigned)s_latest_cdc_seq, (unsigned)decoded);
        if (s_image_cb) {
            s_image_cb(s_latest_cdc_jpeg, s_latest_cdc_jpeg_len,
                       s_latest_cdc_seq);
        }
        cdc_image_reset_locked();
        if (s_cdc_img_done) xSemaphoreGive(s_cdc_img_done);
        return true;
    }

    return false;
}

bool k230_usb_connected(void)
{
    return s_usb_connected && s_usb_dev != NULL && !s_usb_recover_requested;
}

const char *k230_transport_name(void)
{
    return k230_usb_connected() ? "USB" : "USB_OFFLINE";
}

static void usb_request_recovery(const char *reason)
{
    bool newly_requested = false;
    portENTER_CRITICAL(&s_usb_dev_mux);
    if ((s_usb_dev || s_usb_opening_dev) && !s_usb_recover_requested) {
        s_usb_recover_requested = true;
        s_usb_connected = false;
        s_canmv_script_managed = false;
        s_patrol_ready = false;
        newly_requested = true;
    }
    portEXIT_CRITICAL(&s_usb_dev_mux);
    if (newly_requested) {
        ESP_LOGW(TAG, "Schedule K230 CDC reopen: %s",
                 reason ? reason : "transport fault");
    }
}

static esp_err_t usb_send_bytes(const uint8_t *data, size_t len)
{
    cdc_acm_dev_hdl_t dev = s_usb_dev;
    if (!k230_usb_connected() || dev == NULL) return ESP_ERR_INVALID_STATE;

    esp_err_t ret = cdc_acm_host_data_tx_blocking(dev, data, len, K230_USB_TX_TIMEOUT_MS);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "USB TX failed: %s", esp_err_to_name(ret));
        /* Do not clear/free the handle from the sending task.  The connection
         * worker owns the serialized close/reopen lifecycle. */
    }
    return ret;
}

static esp_err_t transport_send_bytes(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return ESP_ERR_INVALID_ARG;

    if (s_tx_lock) xSemaphoreTake(s_tx_lock, portMAX_DELAY);

    esp_err_t ret = usb_send_bytes(data, len);

    if (s_tx_lock) xSemaphoreGive(s_tx_lock);
    return ret;
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* Consume bytes belonging to an outstanding USBDBG response.  Returns the
 * number consumed so any trailing terminal bytes can still reach the line
 * logger. */
static size_t usbdbg_rx_consume(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return 0;

    size_t consumed = 0;
    bool complete = false;
    portENTER_CRITICAL(&s_usbdbg_mux);
    if (s_usbdbg_rx_active && s_usbdbg_sync_mode) {
        while (consumed < len) {
            uint8_t ch = data[consumed++];
            if (s_usbdbg_sync_window_len < sizeof(s_usbdbg_sync_window)) {
                s_usbdbg_sync_window[s_usbdbg_sync_window_len++] = ch;
            } else {
                memmove(&s_usbdbg_sync_window[0], &s_usbdbg_sync_window[1], 3);
                s_usbdbg_sync_window[3] = ch;
            }
            s_usbdbg_sync_discarded++;

            if (s_usbdbg_sync_window_len == 4 &&
                get_le32(s_usbdbg_sync_window) == USBDBG_STATUS_MAGIC) {
                s_usbdbg_rx_active = false;
                s_usbdbg_sync_mode = false;
                s_usbdbg_rx_err = ESP_OK;
                complete = true;
                break;
            }
            if (s_usbdbg_sync_discarded >= USBDBG_SYNC_MAX_DISCARD) {
                s_usbdbg_rx_active = false;
                s_usbdbg_sync_mode = false;
                s_usbdbg_rx_err = ESP_ERR_INVALID_RESPONSE;
                complete = true;
                break;
            }
        }
    } else if (s_usbdbg_rx_active && s_usbdbg_rx_buf &&
               s_usbdbg_rx_received < s_usbdbg_rx_expected) {
        size_t remain = s_usbdbg_rx_expected - s_usbdbg_rx_received;
        consumed = len < remain ? len : remain;
        memcpy(s_usbdbg_rx_buf + s_usbdbg_rx_received, data, consumed);
        s_usbdbg_rx_received += consumed;
        if (s_usbdbg_rx_received == s_usbdbg_rx_expected) {
            s_usbdbg_rx_active = false;
            s_usbdbg_rx_err = ESP_OK;
            complete = true;
        }
    }
    portEXIT_CRITICAL(&s_usbdbg_mux);

    if (complete && s_usbdbg_done) xSemaphoreGive(s_usbdbg_done);
    return consumed;
}

static void usbdbg_abort(esp_err_t err)
{
    bool wake = false;
    portENTER_CRITICAL(&s_usbdbg_mux);
    if (s_usbdbg_rx_active) {
        s_usbdbg_rx_active = false;
        s_usbdbg_sync_mode = false;
        s_usbdbg_rx_err = err;
        wake = true;
    }
    portEXIT_CRITICAL(&s_usbdbg_mux);
    if (wake && s_usbdbg_done) xSemaphoreGive(s_usbdbg_done);
}

/* Caller must hold s_usbdbg_lock.  Command framing matches Canaan's official
 * canmv-vscode-extension backend: 0x30, opcode, little-endian response field. */
static esp_err_t usbdbg_command_read_locked(uint8_t opcode, uint32_t response_field,
                                            uint8_t *out, size_t out_len,
                                            uint32_t timeout_ms)
{
    if (!out || out_len == 0) return ESP_ERR_INVALID_ARG;
    if (!k230_usb_connected()) return ESP_ERR_INVALID_STATE;

    while (xSemaphoreTake(s_usbdbg_done, 0) == pdTRUE) {}

    portENTER_CRITICAL(&s_usbdbg_mux);
    s_usbdbg_rx_buf = out;
    s_usbdbg_rx_expected = out_len;
    s_usbdbg_rx_received = 0;
    s_usbdbg_rx_err = ESP_FAIL;
    s_usbdbg_sync_mode = false;
    s_usbdbg_rx_active = true;
    portEXIT_CRITICAL(&s_usbdbg_mux);

    uint8_t cmd[6] = { USBDBG_PREFIX, opcode, 0, 0, 0, 0 };
    put_le32(&cmd[2], response_field);
    esp_err_t ret = transport_send_bytes(cmd, sizeof(cmd));
    if (ret != ESP_OK) {
        usbdbg_abort(ret);
        return ret;
    }

    if (xSemaphoreTake(s_usbdbg_done, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        usbdbg_abort(ESP_ERR_TIMEOUT);
        ESP_LOGW(TAG, "USBDBG 0x%02x response timeout (%u bytes)",
                 opcode, (unsigned)out_len);
        return ESP_ERR_TIMEOUT;
    }

    portENTER_CRITICAL(&s_usbdbg_mux);
    ret = s_usbdbg_rx_err;
    size_t received = s_usbdbg_rx_received;
    s_usbdbg_rx_buf = NULL;
    s_usbdbg_rx_expected = 0;
    portEXIT_CRITICAL(&s_usbdbg_mux);

    if (ret != ESP_OK) return ret;
    return received == out_len ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

/* Send one QUERY_STATUS probe and scan until the little-endian 0xFFEEBBAA
 * marker appears, discarding stale console output or a tail left by a
 * previous interrupted frame.  Caller must hold s_usbdbg_lock. */
static esp_err_t usbdbg_sync_attempt_locked(uint32_t response_field)
{
    if (!k230_usb_connected()) return ESP_ERR_INVALID_STATE;
    while (xSemaphoreTake(s_usbdbg_done, 0) == pdTRUE) {}

    portENTER_CRITICAL(&s_usbdbg_mux);
    s_usbdbg_rx_buf = NULL;
    s_usbdbg_rx_expected = 0;
    s_usbdbg_rx_received = 0;
    s_usbdbg_rx_err = ESP_FAIL;
    s_usbdbg_sync_mode = true;
    memset(s_usbdbg_sync_window, 0, sizeof(s_usbdbg_sync_window));
    s_usbdbg_sync_window_len = 0;
    s_usbdbg_sync_discarded = 0;
    s_usbdbg_rx_active = true;
    portEXIT_CRITICAL(&s_usbdbg_mux);

    uint8_t cmd[6] = { USBDBG_PREFIX, USBDBG_QUERY_STATUS, 0, 0, 0, 0 };
    put_le32(&cmd[2], response_field);
    esp_err_t ret = transport_send_bytes(cmd, sizeof(cmd));
    if (ret != ESP_OK) {
        usbdbg_abort(ret);
        return ret;
    }

    if (xSemaphoreTake(s_usbdbg_done,
                       pdMS_TO_TICKS(USBDBG_REPLY_TIMEOUT_MS)) != pdTRUE) {
        usbdbg_abort(ESP_ERR_TIMEOUT);
        ESP_LOGW(TAG, "CanMV USBDBG sync timeout (field=%u)",
                 (unsigned)response_field);
        return ESP_ERR_TIMEOUT;
    }

    portENTER_CRITICAL(&s_usbdbg_mux);
    ret = s_usbdbg_rx_err;
    size_t consumed = s_usbdbg_sync_discarded;
    s_usbdbg_rx_buf = NULL;
    s_usbdbg_rx_expected = 0;
    s_usbdbg_sync_mode = false;
    portEXIT_CRITICAL(&s_usbdbg_mux);

    if (ret == ESP_OK) {
        size_t stale = consumed >= 4 ? consumed - 4 : 0;
        if (stale > 0) {
            ESP_LOGW(TAG, "CanMV USBDBG resynced after discarding %u stale bytes",
                     (unsigned)stale);
        }
    }
    return ret;
}

/* Current CanMV hosts use responseField=0.  Some older K230 USBDBG builds use
 * the four-byte IDE attach token, so retry with field=4 before falling back to
 * the legacy framebuffer commands. */
static esp_err_t usbdbg_sync_locked(void)
{
    esp_err_t ret = usbdbg_sync_attempt_locked(0);
    if (ret == ESP_OK || !k230_usb_connected()) return ret;

    ESP_LOGW(TAG, "CanMV QUERY_STATUS field=0 unanswered; try legacy field=4");
    return usbdbg_sync_attempt_locked(4);
}

/* Legacy framebuffer-enable framing is still the compatibility path used by
 * the official CanMV host when capability negotiation is unavailable.  The
 * opcode has a fixed two-byte payload even though the legacy response field
 * is zero. */
static esp_err_t usbdbg_framebuffer_enable_locked(void)
{
    const uint8_t cmd[8] = {
        USBDBG_PREFIX, USBDBG_FB_ENABLE, 0, 0, 0, 0, 1, 0
    };
    return transport_send_bytes(cmd, sizeof(cmd));
}

/* A first USBDBG attach intentionally stops an auto-started main.py on CanMV.
 * Older LushanPi firmware then soft-reboots and auto-runs /sdcard/main.py
 * again.  Prefer waiting for that READY line; SCRIPT_EXEC is only a fallback.
 * Caller must hold s_usbdbg_lock. */
static esp_err_t canmv_start_managed_patrol_locked(void)
{
    static const uint8_t script[] =
        "exec(open('/sdcard/main.py').read())\n";

    s_canmv_script_managed = false;
    s_patrol_ready = false;

    /* field=4 is the cross-version first-attach token.  It must be one
     * standalone six-byte USB write for the v1.7 parser. */
    esp_err_t ret = usbdbg_sync_attempt_locked(4);
    if (ret != ESP_OK) return ret;

    /* On CanMV-K230 v1.3 the first USBDBG attach usually raises IDE interrupt
     * in the boot-time main.py, then MicroPython performs a soft reboot and
     * auto-runs /sdcard/main.py again.  Sending SCRIPT_EXEC during that reboot
     * window can leave the LCD/media pipeline stopped.  Prefer the board's own
     * reboot path and only fall back to SCRIPT_EXEC if READY never returns. */
    for (int wait = 0; wait < 120 && k230_usb_connected() && !s_patrol_ready;
         ++wait) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if (s_patrol_ready) {
        ESP_LOGI(TAG, "CanMV auto-restarted patrol after USBDBG attach");
        goto probe_framebuffer;
    }

    ESP_LOGW(TAG, "CanMV READY not seen after USBDBG attach; try SCRIPT_EXEC");
    if (!k230_usb_connected()) return ESP_ERR_INVALID_STATE;

    uint8_t header[6] = { USBDBG_PREFIX, USBDBG_SCRIPT_EXEC, 0, 0, 0, 0 };
    put_le32(&header[2], (uint32_t)(sizeof(script) - 1));
    ret = transport_send_bytes(header, sizeof(header));
    if (ret != ESP_OK) return ret;

    /* Official CanMV hosts deliberately separate header and payload. */
    vTaskDelay(pdMS_TO_TICKS(500));
    ret = transport_send_bytes(script, sizeof(script) - 1);
    if (ret != ESP_OK) return ret;

    /* Do not assume that sending SCRIPT_EXEC means the media pipeline is
     * ready.  Camera + display initialization takes about two seconds on the
     * LushanPi.  Confirm a real framebuffer before allowing patrol capture. */
    for (int wait = 0; wait < 80 && k230_usb_connected() && !s_patrol_ready;
         ++wait) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!s_patrol_ready) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (!k230_usb_connected()) return ESP_ERR_INVALID_STATE;

probe_framebuffer:
    ret = usbdbg_sync_locked();
    if (ret != ESP_OK) return ret;
    ret = usbdbg_framebuffer_enable_locked();
    if (ret != ESP_OK) return ret;

    uint8_t frame_info[12] = {0};
    for (int attempt = 0; attempt < 32; ++attempt) {
        memset(frame_info, 0, sizeof(frame_info));
        ret = usbdbg_command_read_locked(USBDBG_FRAME_SIZE,
                                         sizeof(frame_info),
                                         frame_info, sizeof(frame_info),
                                         USBDBG_REPLY_TIMEOUT_MS);
        if (ret != ESP_OK) {
            usb_request_recovery("managed framebuffer probe failed");
            return ret;
        }

        uint32_t width = get_le32(&frame_info[0]);
        uint32_t height = get_le32(&frame_info[4]);
        uint32_t jpeg_size = get_le32(&frame_info[8]);
        if (usbdbg_frame_info_valid(width, height, jpeg_size)) {
            s_canmv_script_managed = true;
            s_patrol_ready = true;
            ESP_LOGI(TAG, "CanMV managed patrol ready: %ux%u JPEG=%u",
                     (unsigned)width, (unsigned)height, (unsigned)jpeg_size);
            return ESP_OK;
        }
        if (width > 0 && height > 0 && jpeg_size > 0) {
            ESP_LOGW(TAG, "CanMV framebuffer not ready/useful yet: %ux%u JPEG=%u",
                     (unsigned)width, (unsigned)height, (unsigned)jpeg_size);
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }

    ESP_LOGW(TAG, "CanMV SCRIPT_EXEC sent but framebuffer never became ready");
    return ESP_ERR_TIMEOUT;
}

static void handle_line_locked(const char *line)
{
    if (!line || !line[0]) return;

    if (strncmp(line, "K230_IMG_", 9) == 0) {
        if (s_cdc_img_lock) {
            xSemaphoreTake(s_cdc_img_lock, portMAX_DELAY);
            bool consumed = handle_cdc_image_line_locked(line);
            xSemaphoreGive(s_cdc_img_lock);
            if (consumed) return;
        }
    }

    if (strncmp(line, "K230_READY:", 11) == 0) {
        /* main.py normally auto-starts before a USBDBG host attaches.  The
         * first valid USBDBG command intentionally interrupts that REPL-owned
         * script in CanMV, so seeing K230_READY does NOT mean the script is
         * already IDE/USBDBG managed.  Treating it as managed lets the host
         * consume one cached JPEG and then leaves the LCD black after the
         * automatic script unwinds its Display/Media pipeline. */
        s_patrol_ready = true;
        ESP_LOGI(TAG, "RX(%s): %s", k230_transport_name(), line);
        return;
    }

    ESP_LOGI(TAG, "RX(%s): %s", k230_transport_name(), line);
}

static void handle_line(const char *line)
{
    if (s_rx_lock) xSemaphoreTake(s_rx_lock, portMAX_DELAY);
    handle_line_locked(line);
    if (s_rx_lock) xSemaphoreGive(s_rx_lock);
}

static void feed_line_byte(char *buf, int *pos, size_t cap, uint8_t ch)
{
    if (ch == '\n' || ch == '\r') {
        if (*pos > 0) {
            buf[*pos] = '\0';
            handle_line(buf);
            *pos = 0;
        }
    } else if (*pos < (int)cap - 1) {
        buf[(*pos)++] = (char)ch;
    } else {
        *pos = 0;
        ESP_LOGW(TAG, "Line too long, resync");
    }
}

/*
 * USB CDC callbacks run in the host driver's event path.  They must stay
 * short.  On ESP32-P4 the managed CDC driver does not support RX-buffer
 * append, so every callback must consume its bytes and return true.  Raw
 * USBDBG replies are copied directly to the preallocated destination; only
 * low-rate terminal text is queued for the worker.
 */
static void usb_rx_worker_task(void *arg)
{
    (void)arg;
    k230_usb_rx_chunk_t chunk;

    while (1) {
        if (xQueueReceive(s_usb_rx_queue, &chunk, pdMS_TO_TICKS(250)) != pdTRUE) {
            continue;
        }

        if (s_usb_rx_overflow) {
            if (s_rx_lock) xSemaphoreTake(s_rx_lock, portMAX_DELAY);
            s_usb_line_pos = 0;
            if (s_rx_lock) xSemaphoreGive(s_rx_lock);
            s_usb_rx_overflow = false;
            ESP_LOGW(TAG, "K230 USB RX text queue overflow, resynchronizing");
        }

        for (uint16_t i = 0; i < chunk.len; i++) {
            feed_line_byte(s_usb_line_buf, &s_usb_line_pos,
                           sizeof(s_usb_line_buf), chunk.data[i]);
        }
    }
}

static bool usb_rx_cb(const uint8_t *data, size_t data_len, void *user_arg)
{
    (void)user_arg;
    if (!data || data_len == 0) return true;

    /* Copy an active raw response immediately.  Returning false to request
     * append is not supported by usb_host_cdc_acm on ESP32-P4. */
    size_t offset = usbdbg_rx_consume(data, data_len);

    /* Never parse/reallocate here: queue only trailing terminal text. */
    while (offset < data_len) {
        if (s_usb_rx_overflow || !s_usb_rx_queue) return true;

        k230_usb_rx_chunk_t chunk = {0};
        size_t n = data_len - offset;
        if (n > sizeof(chunk.data)) n = sizeof(chunk.data);
        memcpy(chunk.data, data + offset, n);
        chunk.len = (uint16_t)n;
        if (xQueueSend(s_usb_rx_queue, &chunk, 0) != pdPASS) {
            s_usb_rx_overflow = true;
            return true;
        }
        offset += n;
    }
    return true;
}

static void usb_dev_event_cb(const cdc_acm_host_dev_event_data_t *event, void *user_ctx)
{
    (void)user_ctx;
    if (!event) return;

    switch (event->type) {
    case CDC_ACM_HOST_ERROR: {
        /* usb_host_cdc_acm 2.4.0 does not resubmit an IN transfer after any
         * non-COMPLETED status.  Keeping this handle marked online would make
         * TX appear successful while all later USBDBG replies time out. */
        portENTER_CRITICAL(&s_usb_dev_mux);
        bool first_error = !s_usb_recover_requested;
        s_usb_recover_requested = true;
        s_usb_connected = false;
        s_canmv_script_managed = false;
        s_patrol_ready = false;
        portEXIT_CRITICAL(&s_usb_dev_mux);
        if (first_error) {
            ESP_LOGW(TAG, "USB CDC transfer error status=%d; schedule reopen",
                     event->data.error);
        }
        usbdbg_abort(ESP_FAIL);
        break;
    }
    case CDC_ACM_HOST_DEVICE_DISCONNECTED:
        ESP_LOGW(TAG, "K230 USB CDC disconnected");
        /* Defer close to usb_connect_task.  Another application task may still
         * be returning from a blocking TX with this handle; freeing it in the
         * callback would race that task. */
        portENTER_CRITICAL(&s_usb_dev_mux);
        s_usb_disconnect_generation++;
        if (event->data.cdc_hdl != s_usb_closing_dev &&
            !s_usb_close_pending) {
            s_usb_close_pending = event->data.cdc_hdl;
        }
        if (event->data.cdc_hdl == s_usb_opening_dev) {
            s_usb_opening_disconnected = true;
            s_usb_opening_dev = NULL;
        }
        if (event->data.cdc_hdl == s_usb_dev) {
            s_usb_connected = false;
            s_usb_dev = NULL;
        }
        s_canmv_script_managed = false;
        s_patrol_ready = false;
        portEXIT_CRITICAL(&s_usb_dev_mux);
        usbdbg_abort(ESP_ERR_INVALID_STATE);
        break;
    default:
        break;
    }
}

/* Centralized CDC close ownership.  A disconnect can be delivered while
 * cdc_acm_host_open() is returning, so task-side stale/open-failure paths must
 * first consume a callback-scheduled close for the same handle. */
static void usb_close_handle_in_worker(cdc_acm_dev_hdl_t dev)
{
    if (!dev) return;

    portENTER_CRITICAL(&s_usb_dev_mux);
    if (s_usb_close_pending == dev) s_usb_close_pending = NULL;
    s_usb_closing_dev = dev;
    if (s_usb_dev == dev) {
        s_usb_dev = NULL;
        s_usb_connected = false;
    }
    if (s_usb_opening_dev == dev) {
        s_usb_opening_dev = NULL;
        s_usb_opening_disconnected = true;
    }
    portEXIT_CRITICAL(&s_usb_dev_mux);

    esp_err_t close_ret = cdc_acm_host_close(dev);
    if (close_ret != ESP_OK) {
        ESP_LOGW(TAG, "K230 CDC close failed: %s", esp_err_to_name(close_ret));
    }

    portENTER_CRITICAL(&s_usb_dev_mux);
    if (s_usb_closing_dev == dev) s_usb_closing_dev = NULL;
    portEXIT_CRITICAL(&s_usb_dev_mux);
}

static void usb_host_daemon_task(void *arg)
{
    (void)arg;
    while (1) {
        uint32_t event_flags = 0;
        esp_err_t ret = usb_host_lib_handle_events(pdMS_TO_TICKS(1000), &event_flags);
        if (ret != ESP_OK && ret != ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "USB host events: %s", esp_err_to_name(ret));
        }
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

static void usb_connect_task(void *arg)
{
    (void)arg;

    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };

    esp_err_t ret = usb_host_install(&host_config);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "USB Host installed");
        if (xTaskCreate(usb_host_daemon_task, "k230_usb_host", 4096,
                        NULL, 10, NULL) != pdPASS) {
            ESP_LOGE(TAG, "USB host daemon task create failed");
            ESP_ERROR_CHECK_WITHOUT_ABORT(usb_host_uninstall());
            vTaskDelete(NULL);
            return;
        }
    } else if (ret == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "USB Host already installed, reuse existing host");
    } else {
        ESP_LOGW(TAG, "USB Host install failed: %s", esp_err_to_name(ret));
        vTaskDelete(NULL);
        return;
    }

    ret = cdc_acm_host_install(NULL);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "CDC-ACM install failed: %s", esp_err_to_name(ret));
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "K230 USB CDC scanner started");

    while (1) {
        /* Perform recovery in task context.  cdc_acm_host_close() is blocking
         * and must not run inside the driver's transfer callback. */
        cdc_acm_dev_hdl_t recover_active = NULL;
        cdc_acm_dev_hdl_t recover_opening = NULL;
        cdc_acm_dev_hdl_t close_pending = NULL;
        uint32_t recovery_no = 0;
        bool do_recovery = false;
        bool do_cleanup = false;
        portENTER_CRITICAL(&s_usb_dev_mux);
        close_pending = s_usb_close_pending;
        s_usb_close_pending = NULL;
        if (close_pending) do_cleanup = true;
        if (s_usb_recover_requested) {
            recover_active = s_usb_dev;
            recover_opening = s_usb_opening_dev;
            s_usb_dev = NULL;
            s_usb_opening_dev = NULL;
            s_usb_connected = false;
            s_usb_opening_disconnected = true;
            s_canmv_script_managed = false;
            s_patrol_ready = false;
            s_usb_recover_requested = false;
            s_usb_disconnect_generation++;
            recovery_no = ++s_usb_recovery_streak;
            do_recovery = true;
            do_cleanup = true;
        }
        portEXIT_CRITICAL(&s_usb_dev_mux);

        if (do_cleanup) {
            if (do_recovery) {
                ESP_LOGW(TAG, "K230 USB recovery #%u: close and reopen CDC",
                         (unsigned)recovery_no);
            } else {
                ESP_LOGI(TAG, "Close disconnected K230 CDC handle in worker");
            }

            /* Match the ordering used by capture (USBDBG -> TX).  Once both
             * locks are held, no application task can retain a live handle
             * across cdc_acm_host_close(). */
            if (s_usbdbg_lock) xSemaphoreTake(s_usbdbg_lock, portMAX_DELAY);
            if (s_tx_lock) xSemaphoreTake(s_tx_lock, portMAX_DELAY);
            if (close_pending) {
                usb_close_handle_in_worker(close_pending);
            }
            if (recover_active && recover_active != close_pending) {
                usb_close_handle_in_worker(recover_active);
            }
            if (recover_opening && recover_opening != recover_active &&
                recover_opening != close_pending) {
                usb_close_handle_in_worker(recover_opening);
            }
            if (s_tx_lock) xSemaphoreGive(s_tx_lock);
            if (s_usbdbg_lock) xSemaphoreGive(s_usbdbg_lock);

            if (s_usb_rx_queue) xQueueReset(s_usb_rx_queue);
            s_usb_line_pos = 0;
            s_usb_rx_overflow = false;

            uint32_t backoff_ms = do_recovery
                                    ? 300 + (recovery_no - 1) * 250
                                    : 200;
            if (backoff_ms > 2500) backoff_ms = 2500;
            if (do_recovery && recovery_no >= 3) {
                ESP_LOGW(TAG, "Repeated K230 USB bus errors: check regulated "
                              "5V power, data cable and matching CanMV firmware");
            }
            vTaskDelay(pdMS_TO_TICKS(backoff_ms));
            continue;
        }

        if (!k230_usb_connected()) {
            cdc_acm_dev_hdl_t dev = NULL;
            const cdc_acm_host_device_config_t dev_config = {
                .connection_timeout_ms = K230_USB_OPEN_TIMEOUT_MS,
                .out_buffer_size = K230_USB_OUT_BUF,
                .in_buffer_size = K230_USB_IN_BUF,
                .event_cb = usb_dev_event_cb,
                .data_cb = usb_rx_cb,
                .user_arg = NULL,
            };

            portENTER_CRITICAL(&s_usb_dev_mux);
            uint32_t open_generation = s_usb_disconnect_generation;
            portEXIT_CRITICAL(&s_usb_dev_mux);
            ret = cdc_acm_host_open(CDC_HOST_ANY_VID, CDC_HOST_ANY_PID, 0, &dev_config, &dev);
            if (ret == ESP_OK && dev) {
                bool open_still_valid = false;
                portENTER_CRITICAL(&s_usb_dev_mux);
                if (open_generation == s_usb_disconnect_generation &&
                    !s_usb_recover_requested) {
                    s_usb_opening_dev = dev;
                    s_usb_opening_disconnected = false;
                    open_still_valid = true;
                }
                portEXIT_CRITICAL(&s_usb_dev_mux);

                if (!open_still_valid) {
                    ESP_LOGW(TAG, "K230 CDC open invalidated; close stale handle");
                    usb_close_handle_in_worker(dev);
                    vTaskDelay(pdMS_TO_TICKS(200));
                    continue;
                }

                cdc_acm_line_coding_t line_coding = {
                    .dwDTERate = 12000000,
                    .bCharFormat = 0,
                    .bParityType = 0,
                    .bDataBits = 8,
                };
                esp_err_t line_ret = cdc_acm_host_line_coding_set(dev, &line_coding);
                if (line_ret != ESP_OK) {
                    ESP_LOGW(TAG, "K230 CDC line coding: %s",
                             esp_err_to_name(line_ret));
                }
                /* Official CanMV host performs a real DTR attach edge.  K230
                 * firmware gates USBDBG replies on DTR; merely leaving DTR at
                 * its default value can enumerate CDC but return no frames. */
                esp_err_t dtr_off_ret =
                    cdc_acm_host_set_control_line_state(dev, false, true);
                if (dtr_off_ret != ESP_OK) {
                    ESP_LOGW(TAG, "K230 CDC DTR deassert: %s",
                             esp_err_to_name(dtr_off_ret));
                }
                vTaskDelay(pdMS_TO_TICKS(50));
                esp_err_t dtr_on_ret =
                    cdc_acm_host_set_control_line_state(dev, true, true);
                vTaskDelay(pdMS_TO_TICKS(250));

                if (dtr_on_ret != ESP_OK) {
                    bool close_dev = false;
                    portENTER_CRITICAL(&s_usb_dev_mux);
                    if (!s_usb_opening_disconnected && s_usb_opening_dev == dev &&
                        open_generation == s_usb_disconnect_generation) {
                        close_dev = true;
                    }
                    if (s_usb_opening_dev == dev) s_usb_opening_dev = NULL;
                    portEXIT_CRITICAL(&s_usb_dev_mux);
                    ESP_LOGW(TAG, "K230 CDC DTR assert failed: %s",
                             esp_err_to_name(dtr_on_ret));
                    if (close_dev) {
                        usb_close_handle_in_worker(dev);
                    }
                    continue;
                }

                bool attached = false;
                portENTER_CRITICAL(&s_usb_dev_mux);
                if (!s_usb_opening_disconnected && s_usb_opening_dev == dev &&
                    open_generation == s_usb_disconnect_generation &&
                    !s_usb_recover_requested) {
                    s_usb_dev = dev;
                    s_usb_connected = true;
                    attached = true;
                }
                s_usb_opening_dev = NULL;
                portEXIT_CRITICAL(&s_usb_dev_mux);

                if (attached) {
                    ESP_LOGI(TAG, "K230 USB CDC connected");
                    /* CDC enumerates several seconds before MicroPython and
                     * ide_dbg are fully ready.  A QUERY_STATUS that times out
                     * on P4 but is handled later by K230 can stop auto-main.py
                     * after P4 has already given up.  Wait for the raw READY
                     * line when available, with a bounded boot grace for a
                     * reconnect where main.py is already quiet. */
                    for (int wait = 0; wait < 65 && k230_usb_connected() &&
                                           !s_patrol_ready; ++wait) {
                        vTaskDelay(pdMS_TO_TICKS(100));
                    }

                    if (s_patrol_ready) {
                        ESP_LOGI(TAG, "CanMV auto main.py ready; USBDBG takeover "
                                      "will occur on first patrol");
                    } else {
                        /* Do not send USBDBG commands here: CDC can enumerate
                         * before MicroPython is ready.  The first patrol owns
                         * the complete attach -> cleanup -> SCRIPT_EXEC
                         * transition, even if this READY line was missed. */
                        ESP_LOGW(TAG, "CanMV READY not observed yet; defer "
                                      "USBDBG takeover until first patrol");
                    }
                } else {
                    ESP_LOGW(TAG, "K230 CDC attach invalidated; close handle");
                    usb_close_handle_in_worker(dev);
                }
            } else if (ret != ESP_ERR_NOT_FOUND && ret != ESP_ERR_TIMEOUT) {
                ESP_LOGD(TAG, "USB CDC open: %s", esp_err_to_name(ret));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(k230_usb_connected() ? 1000 : 800));
    }
}

esp_err_t k230_client_init(void)
{
    s_rx_lock = xSemaphoreCreateMutex();
    s_tx_lock = xSemaphoreCreateMutex();
    s_usbdbg_lock = xSemaphoreCreateMutex();
    s_usbdbg_done = xSemaphoreCreateBinary();
    s_cdc_img_lock = xSemaphoreCreateMutex();
    s_cdc_img_done = xSemaphoreCreateBinary();
    s_usb_rx_queue = xQueueCreate(K230_USB_RX_QUEUE_DEPTH, sizeof(k230_usb_rx_chunk_t));
    if (!s_rx_lock || !s_tx_lock ||
        !s_usbdbg_lock || !s_usbdbg_done ||
        !s_cdc_img_lock || !s_cdc_img_done || !s_usb_rx_queue) {
        ESP_LOGE(TAG, "Failed to create K230 synchronization objects");
        return ESP_ERR_NO_MEM;
    }

    TaskHandle_t rx_task = NULL;
    if (xTaskCreate(usb_rx_worker_task, "k230_usb_rx", 8192,
                    NULL, 7, &rx_task) != pdPASS) {
        ESP_LOGE(TAG, "K230 USB RX worker task create failed");
        return ESP_ERR_NO_MEM;
    }

    if (!s_usb_install_attempted) {
        if (xTaskCreate(usb_connect_task, "k230_usb", 8192,
                        NULL, 6, NULL) != pdPASS) {
            ESP_LOGE(TAG, "K230 USB connect task create failed");
            vTaskDelete(rx_task);
            return ESP_ERR_NO_MEM;
        }
        s_usb_install_attempted = true;
    }

    ESP_LOGI(TAG, "K230 client ready: USB CDC only");
    return ESP_OK;
}

esp_err_t k230_patrol_capture(uint8_t **jpeg_out, size_t *jpeg_len)
{
    if (!jpeg_out || !jpeg_len) return ESP_ERR_INVALID_ARG;
    *jpeg_out = NULL;
    *jpeg_len = 0;

    if (!k230_usb_connected()) return ESP_ERR_INVALID_STATE;

    if (!s_cdc_img_lock || !s_cdc_img_done) return ESP_ERR_INVALID_STATE;

    if (cdc_image_take_latest(jpeg_out, jpeg_len, false)) {
        ESP_LOGI(TAG, "Patrol: use latest K230 CDC JPEG %u bytes",
                 (unsigned)*jpeg_len);
        return ESP_OK;
    }

    while (xSemaphoreTake(s_cdc_img_done, 0) == pdTRUE) {}
    int64_t deadline_us = esp_timer_get_time() +
                          (int64_t)K230_CDC_CAPTURE_WAIT_MS * 1000LL;
    while (k230_usb_connected() && esp_timer_get_time() < deadline_us) {
        int64_t remain_us = deadline_us - esp_timer_get_time();
        uint32_t wait_ms = (uint32_t)(remain_us / 1000);
        if (wait_ms > 1000) wait_ms = 1000;
        if (wait_ms == 0) wait_ms = 1;
        xSemaphoreTake(s_cdc_img_done, pdMS_TO_TICKS(wait_ms));
        if (cdc_image_take_latest(jpeg_out, jpeg_len, false)) {
            ESP_LOGI(TAG, "Patrol: received fresh K230 CDC JPEG %u bytes",
                     (unsigned)*jpeg_len);
            return ESP_OK;
        }
    }

    ESP_LOGW(TAG, "Patrol timeout waiting for K230 CDC JPEG");
    return k230_usb_connected() ? ESP_ERR_TIMEOUT : ESP_ERR_INVALID_STATE;
}

esp_err_t k230_patrol_capture_fresh(uint8_t **jpeg_out, size_t *jpeg_len)
{
    if (!jpeg_out || !jpeg_len) return ESP_ERR_INVALID_ARG;
    *jpeg_out = NULL;
    *jpeg_len = 0;

    if (!s_cdc_img_lock || !s_cdc_img_done) return ESP_ERR_INVALID_STATE;

    uint32_t baseline_seq = cdc_image_seq_snapshot();
    if (!k230_usb_connected()) return ESP_ERR_INVALID_STATE;

    /* Discard notifications for frames that predate this request.  A frame
     * can race with this drain; the sequence check below still observes it. */
    while (xSemaphoreTake(s_cdc_img_done, 0) == pdTRUE) {}

    int64_t deadline_us = esp_timer_get_time() +
                          (int64_t)K230_CDC_CAPTURE_WAIT_MS * 1000LL;
    while (k230_usb_connected() && esp_timer_get_time() < deadline_us) {
        if (cdc_image_take_after_seq(baseline_seq, jpeg_out, jpeg_len)) {
            ESP_LOGI(TAG, "Patrol: received next K230 CDC JPEG %u bytes",
                     (unsigned)*jpeg_len);
            return ESP_OK;
        }

        int64_t remain_us = deadline_us - esp_timer_get_time();
        uint32_t wait_ms = (uint32_t)(remain_us / 1000);
        if (wait_ms > 1000) wait_ms = 1000;
        if (wait_ms == 0) wait_ms = 1;
        xSemaphoreTake(s_cdc_img_done, pdMS_TO_TICKS(wait_ms));
        if (cdc_image_take_after_seq(baseline_seq, jpeg_out, jpeg_len)) {
            ESP_LOGI(TAG, "Patrol: received next K230 CDC JPEG %u bytes",
                     (unsigned)*jpeg_len);
            return ESP_OK;
        }
    }

    ESP_LOGW(TAG, "Patrol timeout waiting for next K230 CDC JPEG");
    return k230_usb_connected() ? ESP_ERR_TIMEOUT : ESP_ERR_INVALID_STATE;
}
