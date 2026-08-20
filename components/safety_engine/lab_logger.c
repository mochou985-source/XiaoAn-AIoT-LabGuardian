/* ================================================================
 * lab_logger.c — 断网期间安全事件缓冲（NVS 循环队列）
 * ================================================================ */

#include "lab_logger.h"
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "storage_manager.h"
#include "push_client.h"

static const char *TAG = "LabLog";

#define NVS_NS   "labguard"
#define KEY_BUF  "log_buf"
#define KEY_HEAD "log_head"
#define KEY_CNT  "log_cnt"

static log_event_t s_buf[LAB_LOG_MAX];
static int         s_head  = 0;
static int         s_count = 0;
static bool        s_loaded = false;
static SemaphoreHandle_t s_lock = NULL;
static bool        s_flush_active = false;
static int         s_flush_included = 0;

static void copy_utf8_bounded(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0) return;
    dst[0] = '\0';
    if (!src) return;

    size_t in = 0;
    size_t out = 0;
    const size_t limit = dst_size - 1;
    while (src[in] && out < limit) {
        unsigned char lead = (unsigned char)src[in];
        size_t width = 1;
        if ((lead & 0xE0U) == 0xC0U) width = 2;
        else if ((lead & 0xF0U) == 0xE0U) width = 3;
        else if ((lead & 0xF8U) == 0xF0U) width = 4;

        if (out + width > limit) break;
        bool valid = true;
        for (size_t i = 1; i < width; ++i) {
            unsigned char continuation = (unsigned char)src[in + i];
            if (continuation == 0 || (continuation & 0xC0U) != 0x80U) {
                valid = false;
                break;
            }
        }
        if (!valid) {
            /* Keep the persisted log valid UTF-8 even if a producer supplied
             * a malformed byte sequence. */
            dst[out++] = '?';
            in++;
            continue;
        }
        memcpy(dst + out, src + in, width);
        out += width;
        in += width;
    }
    dst[out] = '\0';
}

static void write_event_to_storage(log_event_type_t type, const char *content)
{
    if (!content) return;

    const char *category =
        type == LOG_SENSOR_ALARM ? "sensor_alarm" :
        type == LOG_FSM_ACTION   ? "response_action" :
        type == LOG_VLM_PATROL   ? "patrol" :
        type == LOG_ACCESS       ? "access" : "system";
    int severity =
        type == LOG_SENSOR_ALARM ? 4 :
        type == LOG_ACCESS       ? 2 :
        type == LOG_VLM_PATROL   ? 3 : 2;
    esp_err_t ret = storage_manager_write_event(category, severity,
                                                "安全事件", content);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "SD evidence write failed: %s", esp_err_to_name(ret));
    }
}

/* The caller must hold s_lock while touching the ring or its NVS image. */
static void load_from_nvs_locked(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;

    size_t sz = sizeof(s_buf);
    int32_t head = 0;
    int32_t count = 0;
    esp_err_t blob_ret = nvs_get_blob(h, KEY_BUF, s_buf, &sz);
    esp_err_t head_ret = nvs_get_i32(h, KEY_HEAD, &head);
    esp_err_t count_ret = nvs_get_i32(h, KEY_CNT, &count);
    nvs_close(h);

    if (blob_ret != ESP_OK || sz != sizeof(s_buf) ||
        head_ret != ESP_OK || count_ret != ESP_OK ||
        head < 0 || head >= LAB_LOG_MAX ||
        count < 0 || count > LAB_LOG_MAX) {
        memset(s_buf, 0, sizeof(s_buf));
        s_head = 0;
        s_count = 0;
        ESP_LOGW(TAG, "Offline event NVS image missing or invalid; start empty");
        return;
    }

    s_head = (int)head;
    s_count = (int)count;
    ESP_LOGI(TAG, "Loaded %d offline events", s_count);
}

static esp_err_t save_to_nvs_locked(void)
{
    nvs_handle_t h;
    esp_err_t ret = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS open failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ret = nvs_set_blob(h, KEY_BUF, s_buf, sizeof(s_buf));
    if (ret == ESP_OK) ret = nvs_set_i32(h, KEY_HEAD, (int32_t)s_head);
    if (ret == ESP_OK) ret = nvs_set_i32(h, KEY_CNT, (int32_t)s_count);
    if (ret == ESP_OK) ret = nvs_commit(h);
    nvs_close(h);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Offline event NVS save failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

void lab_logger_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            ESP_LOGE(TAG, "Failed to create logger mutex");
            return;
        }
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) return;
    s_loaded = false;
    memset(s_buf, 0, sizeof(s_buf));
    s_head = 0;
    s_count = 0;
    s_flush_active = false;
    s_flush_included = 0;
    load_from_nvs_locked();
    s_loaded = true;
    xSemaphoreGive(s_lock);
}

void lab_logger_write(log_event_type_t type, const char *content)
{
    if (!content) return;
    if (!s_lock) {
        write_event_to_storage(type, content);
        return;
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        write_event_to_storage(type, content);
        return;
    }
    if (!s_loaded) {
        xSemaphoreGive(s_lock);
        write_event_to_storage(type, content);
        return;
    }

    if (s_count >= LAB_LOG_MAX && s_flush_active) {
        /* Never overwrite the oldest records while they are awaiting an HTTP
         * ACK.  The new event still goes to SD, and the warning makes the
         * bounded outbox pressure visible. */
        ESP_LOGW(TAG, "Offline outbox full during flush; newest event kept on SD only");
        xSemaphoreGive(s_lock);
        write_event_to_storage(type, content);
        return;
    }

    log_event_t *e = &s_buf[s_head];
    e->boot_ms = esp_timer_get_time() / 1000;
    e->type    = type;

    struct timeval tv;
    gettimeofday(&tv, NULL);
    e->ts_sec = (tv.tv_sec > 1000000000LL) ? tv.tv_sec : 0;

    copy_utf8_bounded(e->content, sizeof(e->content), content);

    s_head = (s_head + 1) % LAB_LOG_MAX;
    if (s_count < LAB_LOG_MAX) s_count++;

    esp_err_t persist_ret = save_to_nvs_locked();
    if (persist_ret != ESP_OK) {
        ESP_LOGW(TAG, "Event remains in RAM/SD but reboot persistence is not guaranteed");
    }
    ESP_LOGI(TAG, "Offline event [%d]: %s", s_count, content);

    /* The ring and its persisted image are now consistent.  Do not keep the
     * logger lock while the independent SD event store performs filesystem
     * I/O. */
    xSemaphoreGive(s_lock);

    write_event_to_storage(type, content);
}

void lab_logger_write_local(log_event_type_t type, const char *content)
{
    write_event_to_storage(type, content);
}

static void flush_push_result(bool delivered, void *user_ctx)
{
    (void)user_ctx;
    if (!s_lock || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) return;
    if (!s_flush_active) {
        xSemaphoreGive(s_lock);
        return;
    }

    int included = s_flush_included;
    if (delivered) {
        if (included > s_count) included = s_count;
        int start = (s_head - s_count + LAB_LOG_MAX) % LAB_LOG_MAX;
        for (int i = 0; i < included; i++) {
            memset(&s_buf[(start + i) % LAB_LOG_MAX], 0, sizeof(log_event_t));
        }
        s_count -= included;
        if (s_count == 0) s_head = 0;
        esp_err_t persist_ret = save_to_nvs_locked();
        if (persist_ret != ESP_OK) {
            ESP_LOGW(TAG, "Flush ACK state not persisted; a reboot may resend this batch");
        }
        ESP_LOGI(TAG, "HTTP ACK received; removed %d offline events, %d remain",
                 included, s_count);
    } else {
        ESP_LOGW(TAG, "Offline event HTTP delivery failed; retain %d events",
                 s_count);
    }

    s_flush_active = false;
    s_flush_included = 0;
    xSemaphoreGive(s_lock);
}

void lab_logger_flush(void)
{
    if (!s_lock) return;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) return;
    if (!s_loaded || s_count == 0) {
        xSemaphoreGive(s_lock);
        return;
    }
    if (s_flush_active) {
        /* A rare worker-allocation failure leaves the accepted request in the
         * push queue.  Periodic flush calls also act as a non-invasive kick;
         * paused clients remain paused. */
        xSemaphoreGive(s_lock);
        push_client_kick();
        return;
    }

    /* Build only complete entries.  A 1 KiB phone payload cannot always hold
     * all 30 ring slots, so later we remove exactly the entries represented in
     * this accepted batch and leave the newer tail for the next flush. */
    enum { HEADER_RESERVE = 64 };
    static char body[1024];
    int pending_before = s_count;
    int start = (s_head - s_count + LAB_LOG_MAX) % LAB_LOG_MAX;
    size_t off = HEADER_RESERVE;
    int included = 0;

    for (int i = 0; i < pending_before; i++) {
        log_event_t *e = &s_buf[(start + i) % LAB_LOG_MAX];
        const char *type_str =
            e->type == LOG_SENSOR_ALARM ? "传感器" :
            e->type == LOG_FSM_ACTION   ? "Tier2"  :
            e->type == LOG_VLM_PATROL   ? "巡检"   :
            e->type == LOG_ACCESS       ? "门禁"   : "其他";
        char line[192];
        int line_len;

        if (e->ts_sec > 0) {
            struct tm t;
            time_t ts = (time_t)e->ts_sec;
            localtime_r(&ts, &t);
            line_len = snprintf(line, sizeof(line),
                                "[%02d:%02d:%02d][%s] %s\n\n",
                                t.tm_hour, t.tm_min, t.tm_sec,
                                type_str, e->content);
        } else {
            line_len = snprintf(line, sizeof(line),
                                "[%s] %s\n\n", type_str, e->content);
        }

        if (line_len < 0 || line_len >= (int)sizeof(line) ||
            off + (size_t)line_len >= sizeof(body)) {
            break;
        }
        memcpy(body + off, line, (size_t)line_len);
        off += (size_t)line_len;
        included++;
    }

    if (included == 0) {
        ESP_LOGW(TAG, "Offline event payload could not fit one entry; keep %d events",
                 s_count);
        xSemaphoreGive(s_lock);
        return;
    }

    char header[HEADER_RESERVE];
    int header_len = snprintf(header, sizeof(header),
                              "离线补发：本批%d条/共%d条\n",
                              included, pending_before);
    if (header_len < 0 || header_len >= (int)sizeof(header)) {
        xSemaphoreGive(s_lock);
        return;
    }
    size_t entries_len = off - HEADER_RESERVE;
    memmove(body + header_len, body + HEADER_RESERVE, entries_len);
    memcpy(body, header, (size_t)header_len);
    body[(size_t)header_len + entries_len] = '\0';

    s_flush_active = true;
    s_flush_included = included;
    xSemaphoreGive(s_lock);

    if (!push_alert_to_phone_with_result("LabGuardian 离线告警补发", body,
                                         flush_push_result, NULL)) {
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_flush_active = false;
            s_flush_included = 0;
            ESP_LOGW(TAG, "Offline event push queue unavailable; keep %d events",
                     s_count);
            xSemaphoreGive(s_lock);
        }
        return;
    }
    ESP_LOGI(TAG, "Queued %d offline events; waiting for HTTP ACK", included);
}
