#include "face_recognizer.h"
#include "face_storage_guard.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <sys/stat.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "driver/ppa.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"
#include "project_config.h"
#include "ui_manager.h"
#include "who_cam.hpp"
#include "who_detect.hpp"
#include "who_frame_cap.hpp"
#include "who_recognition.hpp"
#include "who_task.hpp"

static const char *TAG = "FaceRecog";

/* ══════════════════════════════════════════════════════════════════
 * Product face pipeline:
 *   Core0: WhoP4Cam -> one PPA crop/rotate/scale -> LVGL preview
 *   Core1: latest completed upright frame -> detect/recognize
 * The camera has exactly one frame owner; the detector never dequeues V4L2
 * buffers and therefore cannot hold up or race the visible preview.
 * ══════════════════════════════════════════════════════════════════ */

constexpr int DETECT_ACTIVE_INTERVAL_MS = 120; /* Target period, not an extra delay after inference */
constexpr int PREVIEW_INTERVAL_MS = 66;  /* 15 fps target; exact-size frames avoid LVGL software scaling */
constexpr bool AUTO_RECOG_ENABLED = false; /* Avoid 1s+ background feature matching stalls; verify button still recognizes */
constexpr int AUTO_RECOG_INTERVAL_MS = 3000;
constexpr float SCORE_THR = 0.5f;   /* Match official test defaults */
constexpr float NMS_THR = 0.5f;
constexpr const char *NAME_MAP_PATH = "/spiffs/face_names.txt";
constexpr const char *DB_PATH = "/spiffs/face.db";
static std::atomic<esp_err_t> s_storage_error{ESP_ERR_INVALID_STATE};

/* ── Card geometry (rotation-aware) ─────────────────────────────── */
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
/* The full-screen face viewport in ui_manager is exactly 360x600. */
constexpr uint16_t CARD_INNER_W = 360;
constexpr uint16_t CARD_INNER_H = 600;
#else
constexpr uint16_t CARD_INNER_W = 636;
constexpr uint16_t CARD_INNER_H = 340;
#endif
static uint16_t PREVIEW_W = CARD_INNER_W;
static uint16_t PREVIEW_H = CARD_INNER_H;

/* ── Pipeline objects ────────────────────────────────────────────── */
static who::cam::WhoP4Cam         *s_cam           = nullptr;
static who::frame_cap::WhoFrameCap *s_frame_cap    = nullptr;
static who::frame_cap::WhoFetchNode *s_fetch_node   = nullptr;
static who::detect::WhoDetect     *s_detect        = nullptr;
static who::recognition::WhoRecognitionCore *s_recog = nullptr;
static HumanFaceDetect            *s_detect_model  = nullptr;
static HumanFaceRecognizer        *s_recognizer    = nullptr;
static uint8_t                    *s_preview_buf   = nullptr;
static size_t                      s_preview_buf_size = 0;
static TaskHandle_t                s_preview_task  = nullptr;
static TaskHandle_t                s_detect_task   = nullptr;
static face_result_cb_t            s_cb            = nullptr;

static uint16_t s_cam_w = 0;
static uint16_t s_cam_h = 0;

#if CFG_CAM_PREVIEW_ROTATE_90_CCW
static uint8_t  *s_rotated_detect_buf = nullptr;
static size_t    s_rotated_detect_buf_size = 0;
static uint16_t  s_detect_w = 0, s_detect_h = 0;
static ppa_client_handle_t s_ppa_handle = nullptr;
static SemaphoreHandle_t s_ppa_mutex = nullptr;
static volatile uint32_t s_preview_frame_seq = 0;
static volatile uint32_t s_display_frame_seq = 0;
static uint16_t s_crop_x = 0, s_crop_y = 0;
static uint16_t s_crop_w = 0, s_crop_h = 0;
static float s_ppa_scale = 0.5f;
/* ESP32-P4 uses a 128-byte L2 cache line in this build.  PPA requires both
 * the output address and the advertised output capacity to be cache-line
 * aligned.  Keep the stronger alignment even if a future build selects a
 * smaller cache line. */
constexpr size_t PPA_BUFFER_ALIGNMENT = 128;

static size_t ppa_align_size(size_t size)
{
    return (size + PPA_BUFFER_ALIGNMENT - 1) & ~(PPA_BUFFER_ALIGNMENT - 1);
}
#endif

/* ── Name map & pending commands ──────────────────────────────────── */
enum pending_cmd_t { CMD_NONE = 0, CMD_VERIFY, CMD_REGISTER, CMD_DELETE };
enum visual_state_t { VISUAL_IDLE = 0, VISUAL_NO_FACE, VISUAL_FACE_PENDING,
                      VISUAL_UNKNOWN, VISUAL_AUTHORIZED };

enum command_phase_t { CMD_PHASE_IDLE = 0, CMD_PHASE_QUEUED, CMD_PHASE_RUNNING,
                       CMD_PHASE_CANCELLED_RUNNING, CMD_PHASE_COMPLETING };

struct command_state_t {
    pending_cmd_t cmd;
    command_phase_t phase;
    TickType_t deadline_tick;
    uint32_t generation;
    char register_name[32];
};

struct claimed_command_t {
    pending_cmd_t cmd;
    uint32_t generation;
    char register_name[32];
};

/* The UI/main task produces commands on one core and the detector consumes
 * them on the other.  A volatile enum is not a synchronization primitive:
 * keep the command, deadline, generation and registration-name snapshot in
 * one critical-section protected state object. */
static portMUX_TYPE s_command_mux = portMUX_INITIALIZER_UNLOCKED;
static command_state_t s_command = {
    CMD_NONE, CMD_PHASE_IDLE, 0, 0, ""
};
static uint32_t s_command_generation = 0;
static visual_state_t s_visual_state  = VISUAL_IDLE;
static std::map<uint16_t, std::string> s_id_to_name;
static uint16_t       s_next_id       = 1;
static int64_t        s_last_auto_recog_us = 0;
static SemaphoreHandle_t s_face_db_mutex = nullptr;

constexpr int PENDING_COMMAND_TIMEOUT_MS = 10000;

static bool deadline_reached(TickType_t now, TickType_t deadline)
{
    return deadline != 0 && (int32_t)(now - deadline) >= 0;
}

static void reset_command_locked(void)
{
    s_command.cmd = CMD_NONE;
    s_command.phase = CMD_PHASE_IDLE;
    s_command.deadline_tick = 0;
    s_command.register_name[0] = '\0';
}

static bool command_is_active(void)
{
    bool active;
    portENTER_CRITICAL(&s_command_mux);
    active = s_command.phase != CMD_PHASE_IDLE;
    portEXIT_CRITICAL(&s_command_mux);
    return active;
}

static bool expire_queued_command(void)
{
    bool expired = false;
    TickType_t now = xTaskGetTickCount();
    portENTER_CRITICAL(&s_command_mux);
    if (s_command.phase == CMD_PHASE_QUEUED &&
        deadline_reached(now, s_command.deadline_tick)) {
        reset_command_locked();
        expired = true;
    }
    portEXIT_CRITICAL(&s_command_mux);
    return expired;
}

static bool arm_pending_command(pending_cmd_t cmd, const char *register_name,
                                uint32_t *generation_out)
{
    bool armed = false;
    TickType_t now = xTaskGetTickCount();
    TickType_t deadline = now + pdMS_TO_TICKS(PENDING_COMMAND_TIMEOUT_MS);

    portENTER_CRITICAL(&s_command_mux);
    /* Expire a command here too, so a UI action does not have to wait for the
     * detector's next loop before it can enqueue fresh work. */
    if (s_command.phase == CMD_PHASE_QUEUED &&
        deadline_reached(now, s_command.deadline_tick)) {
        reset_command_locked();
    }

    /* Never overwrite a queued/running command.  In particular, a REGISTER
     * owns its immutable name until the recognizer DB and name map are both
     * committed.  A cancelled RUNNING VERIFY becomes IDLE and may then be
     * followed by a new generation safely. */
    if (s_command.phase == CMD_PHASE_IDLE) {
        uint32_t generation = ++s_command_generation;
        if (generation == 0) generation = ++s_command_generation;
        s_command.cmd = cmd;
        s_command.phase = CMD_PHASE_QUEUED;
        s_command.deadline_tick = deadline;
        s_command.generation = generation;
        if (cmd == CMD_REGISTER && register_name) {
            strncpy(s_command.register_name, register_name,
                    sizeof(s_command.register_name) - 1);
            s_command.register_name[sizeof(s_command.register_name) - 1] = '\0';
        } else {
            s_command.register_name[0] = '\0';
        }
        if (generation_out) *generation_out = generation;
        armed = true;
    }
    portEXIT_CRITICAL(&s_command_mux);
    return armed;
}

static bool claim_pending_command(pending_cmd_t expected,
                                  claimed_command_t *claimed)
{
    bool ok = false;
    TickType_t now = xTaskGetTickCount();
    portENTER_CRITICAL(&s_command_mux);
    if (s_command.phase == CMD_PHASE_QUEUED &&
        deadline_reached(now, s_command.deadline_tick)) {
        reset_command_locked();
    } else if (s_command.phase == CMD_PHASE_QUEUED &&
               s_command.cmd == expected) {
        s_command.phase = CMD_PHASE_RUNNING;
        s_command.deadline_tick = 0;
        if (claimed) {
            claimed->cmd = s_command.cmd;
            claimed->generation = s_command.generation;
            memcpy(claimed->register_name, s_command.register_name,
                   sizeof(claimed->register_name));
        }
        ok = true;
    }
    portEXIT_CRITICAL(&s_command_mux);
    return ok;
}

/* Completion is two-phase.  COMPLETING prevents a newer command from being
 * armed between the generation check and delivery of the old result. */
static bool begin_command_completion(const claimed_command_t &claimed)
{
    bool ok = false;
    portENTER_CRITICAL(&s_command_mux);
    if (s_command.phase == CMD_PHASE_RUNNING &&
        s_command.cmd == claimed.cmd &&
        s_command.generation == claimed.generation) {
        s_command.phase = CMD_PHASE_COMPLETING;
        ok = true;
    }
    portEXIT_CRITICAL(&s_command_mux);
    return ok;
}

static void finish_command_completion(const claimed_command_t &claimed)
{
    portENTER_CRITICAL(&s_command_mux);
    if (s_command.phase == CMD_PHASE_COMPLETING &&
        s_command.cmd == claimed.cmd &&
        s_command.generation == claimed.generation) {
        reset_command_locked();
    }
    portEXIT_CRITICAL(&s_command_mux);
}

static void finish_cancelled_command(const claimed_command_t &claimed)
{
    portENTER_CRITICAL(&s_command_mux);
    if (s_command.phase == CMD_PHASE_CANCELLED_RUNNING &&
        s_command.cmd == claimed.cmd &&
        s_command.generation == claimed.generation) {
        reset_command_locked();
    }
    portEXIT_CRITICAL(&s_command_mux);
}

static bool cancel_pending_action(void)
{
    bool cancelled = false;
    portENTER_CRITICAL(&s_command_mux);
    /* Any command may be withdrawn before a face claims it.  Once REGISTER is
     * running, enroll owns both the feature DB and name-map commit and must
     * finish atomically.  A running VERIFY is safe to invalidate by generation. */
    if (s_command.phase == CMD_PHASE_QUEUED) {
        reset_command_locked();
        cancelled = true;
    } else if (s_command.cmd == CMD_VERIFY &&
               s_command.phase == CMD_PHASE_RUNNING) {
        /* The model call cannot be interrupted safely.  Keep the recognizer
         * exclusively owned until it returns, but mark its result stale. */
        s_command.phase = CMD_PHASE_CANCELLED_RUNNING;
        s_command.deadline_tick = 0;
        cancelled = true;
    }
    portEXIT_CRITICAL(&s_command_mux);
    return cancelled;
}

/* ══════════════════════════════════════════════════════════════════
 * SPIFFS & name map
 * ══════════════════════════════════════════════════════════════════ */

static esp_err_t read_storage(void *partition, size_t offset, void *out, size_t length)
{
    return esp_partition_read(static_cast<const esp_partition_t *>(partition), offset, out, length);
}

static esp_err_t mount_spiffs(void)
{
    if (esp_spiffs_mounted("storage")) return ESP_OK;
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 4,
        .format_if_mount_failed = false,
    };
    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret == ESP_ERR_INVALID_STATE && esp_spiffs_mounted("storage")) return ESP_OK;
    if (ret != ESP_OK) {
        /* Only the exact named data partition can be initialized, and only
         * after reading its ENTIRE contents as erased. A damaged filesystem,
         * old face DB, failed read or encrypted partition is never formatted. */
        const esp_partition_t *partition = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");
        if (ret == ESP_FAIL && partition && !partition->encrypted && !partition->readonly &&
            face_storage_check_blank(partition->size, read_storage,
                                     const_cast<esp_partition_t *>(partition)) == ESP_OK) {
            ESP_LOGW(TAG, "storage is completely erased (%u bytes); initializing new SPIFFS only",
                     (unsigned)partition->size);
            conf.format_if_mount_failed = true;
            ret = esp_vfs_spiffs_register(&conf);
        } else {
            ESP_LOGW(TAG, "storage not confirmed blank; preserving all existing flash contents");
        }
        if (ret != ESP_OK)
            ESP_LOGW(TAG, "Face storage unavailable (%s); camera/detection remain enabled",
                     esp_err_to_name(ret));
    }
    return ret;
}

static bool load_name_map(void)
{
    s_id_to_name.clear();
    s_next_id = 1;
    FILE *f = fopen(NAME_MAP_PATH, "r");
    if (!f) return errno == ENOENT;

    char line[64];
    uint16_t max_id = 0, file_next_id = 0;
    bool valid = true;
    while (fgets(line, sizeof(line), f)) {
        unsigned id = 0; char name[48] = "", extra = 0;
        if (sscanf(line, "#next %u %c", &id, &extra) == 1 && id > 0 && id <= UINT16_MAX) {
            file_next_id = (uint16_t)id; continue;
        }
        if (!strchr(line, '\n') && !feof(f)) { valid = false; break; }
        if (sscanf(line, "%u %47[^\r\n]", &id, name) != 2 || !id || id >= UINT16_MAX ||
            !name[0] || s_id_to_name.count((uint16_t)id)) { valid = false; break; }
        s_id_to_name[(uint16_t)id] = name;
        max_id = std::max(max_id, (uint16_t)id);
    }
    if (ferror(f)) valid = false;
    if (fclose(f) != 0) valid = false;
    if (!valid) { s_id_to_name.clear(); return false; }
    s_next_id = std::max<uint16_t>(file_next_id, max_id + 1);
    if (s_next_id == 0) s_next_id = 1;
    ESP_LOGI(TAG, "Loaded name map: %u users, next_id=%u",
             (unsigned)s_id_to_name.size(), (unsigned)s_next_id);
    return true;
}

/* Validate files before the ESP-DL constructor, whose database load errors
 * are not exposed by its API. Existing malformed files are only read, never
 * truncated/recreated. A missing DB may be created only with no saved names. */
static esp_err_t prepare_feature_database(int feature_length)
{
    if (feature_length <= 0 || feature_length > UINT16_MAX) return ESP_ERR_INVALID_SIZE;
    struct stat info = {};
    if (stat(DB_PATH, &info) != 0) {
        if (errno != ENOENT || !s_id_to_name.empty() || s_next_id != 1) return ESP_FAIL;
        FILE *created = fopen(DB_PATH, "wb");
        if (!created) return ESP_FAIL;
        dl::recognition::database_meta empty = {0, 0, (uint16_t)feature_length};
        bool ok = fwrite(&empty, sizeof(empty), 1, created) == 1;
        if (fflush(created) != 0 || ferror(created)) ok = false;
        if (fclose(created) != 0) ok = false;
        return ok ? ESP_OK : ESP_FAIL;
    }
    FILE *file = fopen(DB_PATH, "rb");
    if (!file) return ESP_FAIL;
    dl::recognition::database_meta meta = {};
    bool ok = fread(&meta, sizeof(meta), 1, file) == 1;
    uint64_t record_bytes = sizeof(uint16_t) + sizeof(float) * (uint64_t)feature_length;
    uint64_t expected_bytes = sizeof(meta) + meta.num_feats_total * record_bytes;
    ok = ok && meta.feat_len == feature_length && meta.num_feats_valid <= meta.num_feats_total &&
         meta.num_feats_total < UINT16_MAX && (uint64_t)info.st_size == expected_bytes &&
         meta.num_feats_valid == s_id_to_name.size() && s_next_id == meta.num_feats_total + 1;
    unsigned valid = 0;
    for (unsigned row = 1; ok && row <= meta.num_feats_total; ++row) {
        uint16_t id = 0;
        ok = fread(&id, sizeof(id), 1, file) == 1;
        if (id) {
            ok = ok && id == row && s_id_to_name.count(id) == 1;
            valid++;
        } else if (s_id_to_name.count((uint16_t)row)) ok = false;
        if (ok && fseek(file, (long)(record_bytes - sizeof(id)), SEEK_CUR) != 0) ok = false;
    }
    if (ferror(file) || valid != meta.num_feats_valid) ok = false;
    if (fclose(file) != 0) ok = false;
    return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static bool save_name_map(void)
{
    /* Caller owns s_face_db_mutex once the runtime is initialized. */
    constexpr const char *temporary = "/spiffs/face_names.tmp";
    constexpr const char *backup = "/spiffs/face_names.bak";
    FILE *f = fopen(temporary, "w");
    if (!f) return false;
    bool ok = fprintf(f, "#next %u\n", (unsigned)s_next_id) >= 0;
    for (const auto &kv : s_id_to_name)
        if (fprintf(f, "%u %s\n", kv.first, kv.second.c_str()) < 0) ok = false;
    if (fflush(f) != 0 || ferror(f)) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok) return false;
    struct stat previous = {};
    bool have_previous = stat(NAME_MAP_PATH, &previous) == 0;
    if (!have_previous && errno != ENOENT) return false;
    if (have_previous) {
        /* SPIFFS rename does not replace an existing destination. Preserve
         * the current committed map before publishing the fully written one. */
        if (remove(backup) != 0 && errno != ENOENT) return false;
        if (rename(NAME_MAP_PATH, backup) != 0) return false;
    }
    if (rename(temporary, NAME_MAP_PATH) != 0) {
        if (have_previous) (void)rename(backup, NAME_MAP_PATH);
        return false;
    }
    return true;
}

static void build_user_list(char *out, size_t out_len, int *out_count)
{
    if (out_len == 0) return;
    out[0] = '\0'; int count = 0;
    if (s_face_db_mutex) xSemaphoreTake(s_face_db_mutex, portMAX_DELAY);
    for (const auto &kv : s_id_to_name) {
        if (count > 0) strncat(out, ",", out_len - strlen(out) - 1);
        strncat(out, kv.second.c_str(), out_len - strlen(out) - 1);
        count++;
    }
    if (s_face_db_mutex) xSemaphoreGive(s_face_db_mutex);
    if (out_count) *out_count = count;
}

static int find_id_by_name(const char *name)
{
    int id = -1;
    if (s_face_db_mutex) xSemaphoreTake(s_face_db_mutex, portMAX_DELAY);
    for (const auto &kv : s_id_to_name) {
        if (kv.second == name) {
            id = (int)kv.first;
            break;
        }
    }
    if (s_face_db_mutex) xSemaphoreGive(s_face_db_mutex);
    return id;
}

static bool copy_name_by_rank(uint16_t rank, char *out, size_t out_len)
{
    if (!out || out_len == 0) return false;
    out[0] = '\0';
    if (rank == 0) return false;
    bool found = false;
    if (s_face_db_mutex) xSemaphoreTake(s_face_db_mutex, portMAX_DELAY);
    uint16_t pos = 1;
    for (const auto &kv : s_id_to_name) {
        if (pos == rank) {
            strncpy(out, kv.second.c_str(), out_len - 1);
            out[out_len - 1] = '\0';
            found = true;
            break;
        }
        pos++;
    }
    if (s_face_db_mutex) xSemaphoreGive(s_face_db_mutex);
    return found;
}

static bool face_db_has_users(void)
{
    bool has_users;
    if (s_face_db_mutex) xSemaphoreTake(s_face_db_mutex, portMAX_DELAY);
    has_users = !s_id_to_name.empty();
    if (s_face_db_mutex) xSemaphoreGive(s_face_db_mutex);
    return has_users;
}

static int face_db_count(void)
{
    int count;
    if (s_face_db_mutex) xSemaphoreTake(s_face_db_mutex, portMAX_DELAY);
    count = (int)s_id_to_name.size();
    if (s_face_db_mutex) xSemaphoreGive(s_face_db_mutex);
    return count;
}

static void notify(face_result_type_t type, const char *name, float confidence)
{
    if (!s_cb) return;
    char users[512] = ""; int count = 0;
    build_user_list(users, sizeof(users), &count);
    s_cb(type, name ? name : "", confidence, count, users);
}

static void set_status_text(const char *text)
{
    ui_manager_show_face_toast(text ? text : "");
}

static esp_err_t storage_unavailable(void)
{
    set_status_text("人脸存储不可用，画面检测可用");
    notify(FACE_STORAGE_UNAVAILABLE, "", 0.0f);
    return ESP_ERR_INVALID_STATE;
}

static esp_err_t enroll_and_save(const dl::image::img_t &img,
                                const std::list<dl::detect::result_t> &faces,
                                const char *name)
{
    if (!s_recognizer || !face_recognizer_storage_ready()) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_face_db_mutex, portMAX_DELAY);
    esp_err_t ret = s_next_id < UINT16_MAX ? s_recognizer->enroll(img, faces) : ESP_ERR_INVALID_SIZE;
    if (ret == ESP_OK) {
        s_id_to_name[s_next_id++] = name;
        if (!save_name_map()) ret = ESP_FAIL;
    }
    /* ESP-DL mutates its in-memory feature list before persisting. A failed
     * write disables later identity operations rather than claiming success. */
    if (ret != ESP_OK) s_storage_error.store(ret, std::memory_order_release);
    xSemaphoreGive(s_face_db_mutex);
    return ret;
}

bool face_recognizer_storage_ready(void)
{
    return s_storage_error.load(std::memory_order_acquire) == ESP_OK;
}

esp_err_t face_recognizer_storage_error(void)
{
    return s_storage_error.load(std::memory_order_acquire);
}

/* ══════════════════════════════════════════════════════════════════
 * Preview (rotation-aware downscale + LVGL update)
 * ══════════════════════════════════════════════════════════════════ */

#if CFG_CAM_PREVIEW_ROTATE_90_CCW
static void compute_preview_geometry(uint32_t sw, uint32_t sh,
                                     uint16_t *out_w, uint16_t *out_h)
{
    if (sw == 1024 && sh == 600) {
        /* PPA scale has 1/16 precision.  Crop the 1024x600 source to 960x576,
         * then rotate and scale by the exactly representable 10/16.  The
         * result is the UI viewport's native 360x600, so LVGL only copies it
         * and never performs a costly per-frame software transform. */
        s_crop_w = 960;
        s_crop_h = 576;
        s_crop_x = (uint16_t)((sw - s_crop_w) / 2);
        s_crop_y = (uint16_t)((sh - s_crop_h) / 2);
        s_ppa_scale = 0.625f;
        *out_w = CARD_INNER_W;
        *out_h = CARD_INNER_H;
        return;
    }

    /* Conservative fallback for an unexpected camera mode: use the full
     * frame and quantize down to the PPA's real 1/16 scale precision. */
    s_crop_x = 0;
    s_crop_y = 0;
    s_crop_w = (uint16_t)sw;
    s_crop_h = (uint16_t)sh;
    float fit = fminf((float)CARD_INNER_W / (float)sh,
                      (float)CARD_INNER_H / (float)sw);
    s_ppa_scale = floorf(fit * 16.0f) / 16.0f;
    if (s_ppa_scale < (1.0f / 16.0f)) s_ppa_scale = 1.0f / 16.0f;
    *out_w = (uint16_t)floorf(sh * s_ppa_scale);
    *out_h = (uint16_t)floorf(sw * s_ppa_scale);
    if (*out_w < 8) *out_w = 8;
    if (*out_h < 8) *out_h = 8;
    *out_w &= ~1U;
    *out_h &= ~1U;
}

static void downscale_rgb565_rot90_ccw(const uint8_t *src, uint32_t sw, uint32_t sh,
                                        uint8_t *dst, uint32_t dw, uint32_t dh)
{
    (void)sh;
    const uint16_t *s = reinterpret_cast<const uint16_t *>(src);
    uint16_t *d = reinterpret_cast<uint16_t *>(dst);
    for (uint32_t dx = 0; dx < dw; ++dx) {
        uint32_t sy = s_crop_y + dx * s_crop_h / dw;
        const uint16_t *srow = s + (size_t)sy * sw;
        for (uint32_t dy = 0; dy < dh; ++dy) {
            uint32_t sx = s_crop_x + s_crop_w - 1 - (dy * s_crop_w / dh);
            d[(size_t)dy * dw + dx] = srow[sx];
        }
    }
}

/* Startup can run immediately after a high-memory voice/cloud transaction.
 * If any allocation or task creation fails, release every partially-created
 * owner so opening the page again can retry without rebooting.  Call only
 * before the runtime tasks are live, or after they have been deleted. */
static void release_rotated_runtime_resources(void)
{
    if (s_ppa_handle) {
        ppa_unregister_client(s_ppa_handle);
        s_ppa_handle = nullptr;
    }
    if (s_ppa_mutex) {
        vSemaphoreDelete(s_ppa_mutex);
        s_ppa_mutex = nullptr;
    }
    if (s_rotated_detect_buf) {
        heap_caps_free(s_rotated_detect_buf);
        s_rotated_detect_buf = nullptr;
    }
    if (s_preview_buf) {
        heap_caps_free(s_preview_buf);
        s_preview_buf = nullptr;
    }
    if (s_cam) {
        delete s_cam;
        s_cam = nullptr;
    }
    s_preview_buf_size = 0;
    s_rotated_detect_buf_size = 0;
    s_preview_frame_seq = 0;
    s_display_frame_seq = 0;
    s_cam_w = s_cam_h = 0;
    s_detect_w = s_detect_h = 0;
}
#endif

/* Non-rotated nearest-neighbour LUT */
#if !CFG_CAM_PREVIEW_ROTATE_90_CCW
static uint32_t s_row_lut[CARD_INNER_H];
static uint32_t s_col_lut[CARD_INNER_W];
static uint32_t s_lut_sw = 0, s_lut_sh = 0;

static void build_downscale_lut(uint32_t sw, uint32_t sh)
{
    if (s_lut_sw == sw && s_lut_sh == sh) return;
    for (uint32_t dy = 0; dy < PREVIEW_H; ++dy) s_row_lut[dy] = dy * sh / PREVIEW_H;
    for (uint32_t dx = 0; dx < PREVIEW_W; ++dx) s_col_lut[dx] = dx * sw / PREVIEW_W;
    s_lut_sw = sw; s_lut_sh = sh;
}

static void downscale_rgb565_nearest(const uint8_t *src, uint32_t sw, uint32_t sh,
                                     uint8_t *dst, uint32_t dw, uint32_t dh)
{
    if (s_lut_sw != sw || s_lut_sh != sh) build_downscale_lut(sw, sh);
    const uint16_t *s = reinterpret_cast<const uint16_t *>(src);
    uint16_t *d = reinterpret_cast<uint16_t *>(dst);
    for (uint32_t dy = 0; dy < dh; ++dy) {
        const uint16_t *srow = s + (size_t)s_row_lut[dy] * sw;
        uint16_t *drow = d + (size_t)dy * dw;
        for (uint32_t dx = 0; dx < dw; ++dx)
            drow[dx] = srow[s_col_lut[dx]];
    }
}
#endif

static void update_preview(const who::cam::cam_fb_t *fb)
{
    if (!fb || !fb->buf || !ui_manager_is_face_popup_visible()) return;

    /* One producer owns rotation.  Detection copies this completed upright
     * frame into a private buffer instead of running a second PPA operation. */
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
    if (!s_ppa_handle || !s_ppa_mutex ||
        xSemaphoreTake(s_ppa_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return;
    }

    ppa_srm_oper_config_t srm = {};
    srm.in.buffer         = fb->buf;
    srm.in.pic_w          = fb->width;
    srm.in.pic_h          = fb->height;
    srm.in.block_w        = s_crop_w;
    srm.in.block_h        = s_crop_h;
    srm.in.block_offset_x = s_crop_x;
    srm.in.block_offset_y = s_crop_y;
    srm.in.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
    srm.out.buffer        = s_preview_buf;
    srm.out.buffer_size   = s_preview_buf_size;
    srm.out.pic_w         = PREVIEW_W;
    srm.out.pic_h         = PREVIEW_H;
    srm.out.srm_cm        = PPA_SRM_COLOR_MODE_RGB565;
    srm.rotation_angle    = PPA_SRM_ROTATION_ANGLE_90;
    srm.scale_x           = s_ppa_scale;
    srm.scale_y           = s_ppa_scale;
    srm.mode              = PPA_TRANS_MODE_BLOCKING;

    esp_err_t ppa_ret = ppa_do_scale_rotate_mirror(s_ppa_handle, &srm);
    if (ppa_ret != ESP_OK) {
        static uint32_t s_preview_ppa_errors = 0;
        if ((++s_preview_ppa_errors % 50) == 1) {
            ESP_LOGW(TAG, "PPA preview failed: %s; using CPU fallback",
                     esp_err_to_name(ppa_ret));
        }
        downscale_rgb565_rot90_ccw(
            reinterpret_cast<const uint8_t *>(fb->buf),
            fb->width, fb->height,
            s_preview_buf, PREVIEW_W, PREVIEW_H);
    }
    ++s_preview_frame_seq;
    xSemaphoreGive(s_ppa_mutex);
#else
    downscale_rgb565_nearest(reinterpret_cast<const uint8_t *>(fb->buf),
                             fb->width, fb->height,
                             s_preview_buf, PREVIEW_W, PREVIEW_H);
#endif
    if (ui_manager_update_camera_image(PREVIEW_W, PREVIEW_H, s_preview_buf,
                                       (size_t)PREVIEW_W * PREVIEW_H * 2)) {
        ++s_display_frame_seq;
    }
}

/* Preview task: target 15 fps.  This is smooth enough for a door terminal and
 * leaves deterministic time for real-time boxes and the rest of the product. */
static void face_preview_task(void *arg)
{
    (void)arg;

    while (true) {
        /* Face preview belongs exclusively to the face page.  Keeping the
         * scaler/LVGL upload active after leaving that page wastes PSRAM
         * bandwidth and used to contend with MaixCAM Pro USB evidence reception. */
        if (!ui_manager_is_face_popup_visible()) {
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }
        TickType_t cycle_start = xTaskGetTickCount();
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
        /* Single-owner capture: keep the V4L2 buffer until blocking PPA has
         * finished, then return it explicitly.  cam_fb_peek() would expose an
         * unreferenced ring pointer that Fetch may recycle during a slow frame. */
        who::cam::cam_fb_t *fb = s_cam ? s_cam->cam_fb_get() : nullptr;
#else
        who::cam::cam_fb_t *fb = s_fetch_node ? s_fetch_node->cam_fb_peek() : nullptr;
#endif
        if (fb && fb->buf) {
            update_preview(fb);
        }
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
        if (fb && s_cam) {
            s_cam->cam_fb_return(fb);
        }
#endif
        TickType_t elapsed = xTaskGetTickCount() - cycle_start;
        TickType_t target = pdMS_TO_TICKS(PREVIEW_INTERVAL_MS);
        if (elapsed < target) {
            vTaskDelay(target - elapsed);
        } else {
            /* taskYIELD() only hands the CPU to an equal-priority task.  A
             * one-tick block lets lower-priority system work run even after
             * an overloaded frame. */
            vTaskDelay(1);
        }
    }
}

/* ══════════════════════════════════════════════════════════════════
 * Face box → UI (rotation-aware coordinate transform)
 * ══════════════════════════════════════════════════════════════════ */

static void update_box(const dl::detect::result_t *best,
                       uint32_t src_w, uint32_t src_h, ui_face_box_state_t state)
{
    if (!best || best->box.size() < 4) {
        ui_manager_show_face_box(false, UI_FACE_BOX_PENDING, 0, 0, 0, 0, src_w, src_h);
        return;
    }
    /* The rotated detector reports coordinates in its upright input space.
     * Pass the actual dimensions so the UI maps the box onto the preview. */
    ui_manager_show_face_box(true, state,
                             best->box[0], best->box[1], best->box[2], best->box[3],
                             src_w, src_h);
}

#if CFG_CAM_PREVIEW_ROTATE_90_CCW
/* Detection consumes a private copy of the latest upright preview frame.
 * PPA is intentionally owned by the preview producer only. */
static void face_rotated_detect_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(500));
    ESP_LOGI(TAG, "RotDetect: %ux%u shared upright frames", s_detect_w, s_detect_h);
    uint32_t last_detect_seq = 0;
    uint32_t stats_preview_seq = 0;
    uint32_t stats_display_seq = 0;
    uint32_t stats_detect_frames = 0;
    int64_t stats_start_us = 0;

    while (true) {
        const bool active_face_ui = ui_manager_is_face_popup_visible() || command_is_active();
        if (!active_face_ui) {
            /* No background identity scanning: face detection is an explicit
             * P4 face-page function, independent of MaixCAM Pro patrol. */
            vTaskDelay(pdMS_TO_TICKS(500));
            stats_start_us = 0;
            continue;
        }
        TickType_t cycle_start = xTaskGetTickCount();

        if (expire_queued_command()) {
            set_status_text("操作已超时，请重试");
        }

        int64_t copy_start_us = esp_timer_get_time();
        uint32_t copied_seq = 0;
        if (!s_ppa_mutex ||
            xSemaphoreTake(s_ppa_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        copied_seq = s_preview_frame_seq;
        if (copied_seq == 0 || copied_seq == last_detect_seq) {
            xSemaphoreGive(s_ppa_mutex);
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        memcpy(s_rotated_detect_buf, s_preview_buf,
               (size_t)s_detect_w * s_detect_h * 2);
        xSemaphoreGive(s_ppa_mutex);
        last_detect_seq = copied_seq;
        int64_t copy_cost_ms = (esp_timer_get_time() - copy_start_us) / 1000;

        who::cam::cam_fb_t rot_fb = {};
        rot_fb.buf = s_rotated_detect_buf;
        rot_fb.width = s_detect_w; rot_fb.height = s_detect_h;
        rot_fb.len = (size_t)s_detect_w * s_detect_h * 2;
        rot_fb.format = who::cam::cam_fb_fmt_t::CAM_FB_FMT_RGB565;

        dl::image::img_t img = static_cast<dl::image::img_t>(rot_fb);
        int64_t detect_start_us = esp_timer_get_time();
        auto &det_res = s_detect_model->run(img);
        int64_t detect_cost_ms = (esp_timer_get_time() - detect_start_us) / 1000;
        ++stats_detect_frames;
        int64_t stats_now_us = esp_timer_get_time();
        if (stats_start_us == 0) {
            stats_start_us = stats_now_us;
            stats_preview_seq = copied_seq;
            stats_display_seq = s_display_frame_seq;
            stats_detect_frames = 0;
        } else if (stats_now_us - stats_start_us >= 5000000) {
            uint32_t elapsed_ms = (uint32_t)((stats_now_us - stats_start_us) / 1000);
            uint32_t preview_x10 = elapsed_ms > 0
                ? (uint32_t)(((uint64_t)(copied_seq - stats_preview_seq) * 10000U) / elapsed_ms)
                : 0;
            uint32_t detect_x10 = elapsed_ms > 0
                ? (uint32_t)(((uint64_t)stats_detect_frames * 10000U) / elapsed_ms)
                : 0;
            uint32_t display_seq = s_display_frame_seq;
            uint32_t display_x10 = elapsed_ms > 0
                ? (uint32_t)(((uint64_t)(display_seq - stats_display_seq) * 10000U) / elapsed_ms)
                : 0;
            ESP_LOGI(TAG,
                     "Face perf: camera=%u.%u display=%u.%u detect=%u.%u fps copy=%lld ms infer=%lld ms",
                     preview_x10 / 10, preview_x10 % 10,
                     display_x10 / 10, display_x10 % 10,
                     detect_x10 / 10, detect_x10 % 10,
                     (long long)copy_cost_ms, (long long)detect_cost_ms);
            stats_start_us = stats_now_us;
            stats_preview_seq = copied_seq;
            stats_display_seq = display_seq;
            stats_detect_frames = 0;
        }
        static int s_cost_log_div = 0;
        if ((copy_cost_ms > 40 || detect_cost_ms > 120) && ((++s_cost_log_div % 5) == 0)) {
            ESP_LOGW(TAG, "Face detect frame cost: copy=%lld ms detect=%lld ms target=%d ms",
                     (long long)copy_cost_ms, (long long)detect_cost_ms,
                     DETECT_ACTIVE_INTERVAL_MS);
        }
        const dl::detect::result_t *best = det_res.empty() ? nullptr : &det_res.front();
        claimed_command_t command = {};
        const bool register_claimed = best && claim_pending_command(CMD_REGISTER, &command);
        const bool verify_claimed = best && !register_claimed &&
                                    claim_pending_command(CMD_VERIFY, &command);

        if (!best) {
            update_box(nullptr, s_detect_w, s_detect_h, UI_FACE_BOX_PENDING);
            if (s_visual_state != VISUAL_NO_FACE) {
                s_visual_state = VISUAL_NO_FACE;
                set_status_text("未检测到人脸");
                notify(FACE_NO_FACE, "", 0.0f);
            }
        } else if (register_claimed) {
            update_box(best, s_detect_w, s_detect_h, UI_FACE_BOX_PENDING);
            esp_err_t enroll_ret = enroll_and_save(img, det_res, command.register_name);
            const bool register_completion_owned = begin_command_completion(command);
            if (!register_completion_owned) {
                ESP_LOGE(TAG, "Stale REGISTER generation %lu after enroll",
                         (unsigned long)command.generation);
            } else if (enroll_ret == ESP_OK) {
                s_visual_state = VISUAL_AUTHORIZED; set_status_text(command.register_name);
                notify(FACE_REGISTERED, command.register_name, 0.0f);
            } else { storage_unavailable(); }
            if (register_completion_owned) finish_command_completion(command);
        } else if (verify_claimed ||
                   (AUTO_RECOG_ENABLED && face_db_has_users() &&
                    (esp_timer_get_time() - s_last_auto_recog_us) >=
                        (int64_t)AUTO_RECOG_INTERVAL_MS * 1000)) {
            bool manual_verify = verify_claimed;
            int64_t recog_start_us = esp_timer_get_time();
            auto rec = s_recognizer->recognize(img, det_res);
            int64_t recog_cost_ms = (esp_timer_get_time() - recog_start_us) / 1000;
            if (recog_cost_ms > 80) {
                ESP_LOGW(TAG,
                         "Face recognize cost %lld ms (internal=%u largest=%u psram=%u)",
                         (long long)recog_cost_ms,
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
            }
            if (!manual_verify) s_last_auto_recog_us = esp_timer_get_time();
            const bool deliver_result = !manual_verify ||
                                        begin_command_completion(command);
            if (!deliver_result) {
                ESP_LOGI(TAG, "Discarding stale VERIFY generation %lu",
                         (unsigned long)command.generation);
                finish_cancelled_command(command);
            } else if (rec.empty()) {
                update_box(best, s_detect_w, s_detect_h, UI_FACE_BOX_REJECTED);
                /* A manual verification must always emit one terminal result
                 * even when the previous passive frame was already UNKNOWN;
                 * otherwise the one-shot door window would remain armed. */
                if (manual_verify || s_visual_state != VISUAL_UNKNOWN) {
                    s_visual_state = VISUAL_UNKNOWN; set_status_text("陌生人");
                    notify(FACE_UNKNOWN, "", 0.0f);
                }
            } else {
                char name[48];
                if (copy_name_by_rank(rec[0].id, name, sizeof(name)) && name[0]) {
                    update_box(best, s_detect_w, s_detect_h, UI_FACE_BOX_AUTHORIZED);
                    s_visual_state = VISUAL_AUTHORIZED;
                    set_status_text(name);
                    notify(FACE_AUTHORIZED, name, rec[0].similarity);
                    ESP_LOGI(TAG, "Match: %s sim=%.2f", name, (double)rec[0].similarity);
                } else {
                    /* A feature without a matching name-map entry is never an
                     * authorized identity.  Fail closed if DB metadata drifts. */
                    update_box(best, s_detect_w, s_detect_h, UI_FACE_BOX_REJECTED);
                    s_visual_state = VISUAL_UNKNOWN;
                    set_status_text("陌生人");
                    notify(FACE_UNKNOWN, "", 0.0f);
                    ESP_LOGW(TAG, "Recognition id %u missing from name map",
                             (unsigned)rec[0].id);
                }
            }
            if (manual_verify && deliver_result) finish_command_completion(command);
        } else {
            /* Keep a confirmed identity green until the face leaves the frame.
             * Ordinary detection is neither an authorization nor a rejection. */
            ui_face_box_state_t state = s_visual_state == VISUAL_AUTHORIZED
                ? UI_FACE_BOX_AUTHORIZED
                : (s_visual_state == VISUAL_UNKNOWN ? UI_FACE_BOX_REJECTED
                                                     : UI_FACE_BOX_PENDING);
            update_box(best, s_detect_w, s_detect_h, state);
            if (s_visual_state == VISUAL_IDLE || s_visual_state == VISUAL_NO_FACE) {
                s_visual_state = VISUAL_FACE_PENDING;
                set_status_text(face_recognizer_storage_ready() ? "检测到人脸，请点按验证" : "检测到人脸，存储不可用");
            }
        }

        TickType_t elapsed = xTaskGetTickCount() - cycle_start;
        TickType_t target = pdMS_TO_TICKS(DETECT_ACTIVE_INTERVAL_MS);
        if (elapsed < target) {
            vTaskDelay(target - elapsed);
        } else {
            /* Do not monopolize Core1 when inference overruns the target. */
            vTaskDelay(1);
        }
    }
}
#endif

/* ══════════════════════════════════════════════════════════════════
 * WhoDetect result callback (runs in detect task context)
 * ══════════════════════════════════════════════════════════════════ */

#if !CFG_CAM_PREVIEW_ROTATE_90_CCW
static void on_detect_result(const who::detect::WhoDetect::result_t &result)
{
    const auto &det_res = result.det_res;
    const dl::detect::result_t *best = det_res.empty() ? nullptr : &det_res.front();
    claimed_command_t command = {};
    const bool register_claimed = best && claim_pending_command(CMD_REGISTER, &command);
    /* Non-rotated mode: frames from FetchNode are upright, face box maps directly. */

    if (!best) {
        update_box(nullptr, s_cam_w, s_cam_h, UI_FACE_BOX_PENDING);
        if (s_visual_state != VISUAL_NO_FACE) {
            s_visual_state = VISUAL_NO_FACE;
            set_status_text("未检测到人脸");
            notify(FACE_NO_FACE, "", 0.0f);
        }
    } else if (register_claimed) {
        update_box(best, s_cam_w, s_cam_h, UI_FACE_BOX_PENDING);
        esp_err_t ret = enroll_and_save(result.img, det_res, command.register_name);
        const bool completion_owned = begin_command_completion(command);
        if (completion_owned && ret == ESP_OK) {
            s_visual_state = VISUAL_AUTHORIZED;
            set_status_text(command.register_name);
            notify(FACE_REGISTERED, command.register_name, 0.0f);
            ESP_LOGI(TAG, "Enroll and name persistence completed");
        } else if (completion_owned) {
            ESP_LOGW(TAG, "Enroll failed");
            storage_unavailable();
        }
        if (completion_owned) finish_command_completion(command);
    } else {
        /* Regular detection — recognition runs via WhoRecognitionCore events */
        ui_face_box_state_t state = s_visual_state == VISUAL_AUTHORIZED
            ? UI_FACE_BOX_AUTHORIZED
            : (s_visual_state == VISUAL_UNKNOWN ? UI_FACE_BOX_REJECTED
                                                 : UI_FACE_BOX_PENDING);
        update_box(best, s_cam_w, s_cam_h, state);
        if (s_visual_state == VISUAL_IDLE || s_visual_state == VISUAL_NO_FACE) {
            s_visual_state = VISUAL_FACE_PENDING;
            set_status_text(face_recognizer_storage_ready() ? "检测到人脸，请点按验证" : "检测到人脸，存储不可用");
        }
    }
}

/* ══════════════════════════════════════════════════════════════════
 * WhoRecognitionCore result callback
 * ══════════════════════════════════════════════════════════════════ */

static void on_recognition_result(const std::string &result_str)
{
    /* result_str format: "id: N, sim: X.XX" (from official test) */
    ESP_LOGI(TAG, "Recognition: %s", result_str.c_str());
    claimed_command_t command = {};
    if (!claim_pending_command(CMD_VERIFY, &command) ||
        !begin_command_completion(command)) {
        ESP_LOGI(TAG, "Discarding recognition result without a live VERIFY command");
        return;
    }

    /* Parse: "id: N, sim: X.XX" */
    uint16_t id = 0; float sim = 0;
    if (sscanf(result_str.c_str(), "id: %hu, sim: %f", &id, &sim) >= 1) {
        char name[48];
        if (copy_name_by_rank(id, name, sizeof(name))) {
            set_status_text(name);
            notify(FACE_AUTHORIZED, name, sim);
        } else {
            set_status_text("陌生人");
            notify(FACE_UNKNOWN, "", 0.0f);
        }
    }
    finish_command_completion(command);
}

static void on_recog_detect_result(const who::detect::WhoDetect::result_t &result)
{
    /* Recognition-triggered detection — use if we need different behavior */
}
#endif

/* ══════════════════════════════════════════════════════════════════
 * Init & start
 * ══════════════════════════════════════════════════════════════════ */

esp_err_t face_recognizer_init(void)
{
    if (s_detect_model) return ESP_OK;
    esp_err_t storage_ret = mount_spiffs();
    if (!s_face_db_mutex) s_face_db_mutex = xSemaphoreCreateMutex();
    if (!s_face_db_mutex) {
        ESP_LOGE(TAG, "Face database mutex allocation failed");
        return ESP_ERR_NO_MEM;
    }
    if (storage_ret == ESP_OK && !load_name_map()) storage_ret = ESP_FAIL;

    /* Detection model */
    s_detect_model = new HumanFaceDetect(
        static_cast<HumanFaceDetect::model_type_t>(CONFIG_DEFAULT_HUMAN_FACE_DETECT_MODEL), false);
    s_detect_model->set_score_thr(SCORE_THR, 0);
    s_detect_model->set_score_thr(SCORE_THR, 1);
    s_detect_model->set_nms_thr(NMS_THR, 0);
    s_detect_model->set_nms_thr(NMS_THR, 1);

    /* The detector/preview need no identity database. Do not construct the
     * file-backed recognizer when storage is unavailable. */
    if (storage_ret == ESP_OK) {
        s_recognizer = new HumanFaceRecognizer(DB_PATH);
        int feat_len = s_recognizer->get_feat_model()->get_feat_len();
        storage_ret = prepare_feature_database(feat_len);
        if (storage_ret == ESP_OK && s_recognizer->get_num_feats() != (int)s_id_to_name.size())
            storage_ret = ESP_FAIL;
        if (storage_ret != ESP_OK) {
            ESP_LOGW(TAG, "Identity files unavailable/inconsistent; preserved for recovery");
            delete s_recognizer;
            s_recognizer = nullptr;
        }
    }
    s_storage_error.store(storage_ret, std::memory_order_release);
    if (storage_ret == ESP_OK) {
        ESP_LOGI(TAG, "Identity storage ready - %u users enrolled", (unsigned)face_db_count());
        set_status_text(face_db_has_users() ? "人脸识别就绪" : "暂无注册人脸");
    } else {
        ESP_LOGW(TAG, "Detection-only mode: camera/PPA enabled; identity commands disabled");
        storage_unavailable();
    }
    return ESP_OK;
}

esp_err_t face_recognizer_start_runtime(void)
{
    if (!s_detect_model) return ESP_ERR_INVALID_STATE;
    if (s_preview_task) return ESP_OK;
    /* A previous partial startup may already own /dev/video0.  Never call the
     * ESP-WHO camera constructor again in that state: its internal
     * ESP_ERROR_CHECK would abort when buffers are still streaming. */
    if (s_cam || s_frame_cap || s_fetch_node || s_detect_task) {
        ESP_LOGE(TAG, "Face runtime is partially initialized; reboot required before retry");
        return ESP_ERR_INVALID_STATE;
    }

    /* ── 1. Camera ── */
    /* The direct single-owner path needs only triple buffering.  Six buffers
     * were required by the old multi-consumer ring and added visible FIFO lag
     * between the face and its rectangle. */
    s_cam = new who::cam::WhoP4Cam(V4L2_PIX_FMT_RGB565, 3);
    if (!s_cam || s_cam->get_fb_width() == 0 || s_cam->get_fb_height() == 0) {
        ESP_LOGE(TAG, "WhoP4Cam init failed");
        delete s_cam; s_cam = nullptr;
        return ESP_FAIL;
    }
    s_cam_w = s_cam->get_fb_width();
    s_cam_h = s_cam->get_fb_height();
    ESP_LOGI(TAG, "WhoP4Cam ready: %ux%u", s_cam_w, s_cam_h);

#if CFG_CAM_PREVIEW_ROTATE_90_CCW
    compute_preview_geometry(s_cam_w, s_cam_h, &PREVIEW_W, &PREVIEW_H);
    ESP_LOGI(TAG,
             "Rotate 90° CCW: source=%ux%u crop=%ux%u@(%u,%u) scale=%.4f -> %ux%u",
             s_cam_w, s_cam_h, s_crop_w, s_crop_h, s_crop_x, s_crop_y,
             (double)s_ppa_scale, PREVIEW_W, PREVIEW_H);
#endif

    /* ── 2. Preview buffer ── */
    const size_t preview_image_bytes = (size_t)PREVIEW_W * PREVIEW_H * 2;
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
    s_preview_buf_size = ppa_align_size(preview_image_bytes);
    s_preview_buf = static_cast<uint8_t *>(heap_caps_aligned_alloc(
        PPA_BUFFER_ALIGNMENT, s_preview_buf_size,
#else
    s_preview_buf_size = preview_image_bytes;
    s_preview_buf = static_cast<uint8_t *>(heap_caps_malloc(
        s_preview_buf_size,
#endif
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
        MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_CACHE_ALIGNED | MALLOC_CAP_8BIT
#else
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
#endif
    ));
    if (!s_preview_buf) {
        ESP_LOGE(TAG, "Preview buffer alloc failed");
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
        release_rotated_runtime_resources();
#else
        delete s_cam; s_cam = nullptr;
#endif
        return ESP_ERR_NO_MEM;
    }

    /* The rotated product path has one camera-frame owner (preview task).
     * Retain ESP-WHO FrameCap only for the optional non-rotated build. */
#if !CFG_CAM_PREVIEW_ROTATE_90_CCW
    s_frame_cap = new who::frame_cap::WhoFrameCap();
    s_frame_cap->add_node<who::frame_cap::WhoFetchNode>("Fetch", s_cam);
    s_fetch_node = static_cast<who::frame_cap::WhoFetchNode *>(s_frame_cap->get_node(0));
#endif

#if CFG_CAM_PREVIEW_ROTATE_90_CCW
    /* ── 4. Private upright frame for the detector ── */
    /* Detect on the same upright size as the visible preview.  Full 600x1024
     * inference was accurate but visibly stalled the integrated product UI. */
    s_detect_w = PREVIEW_W;
    s_detect_h = PREVIEW_H;
    size_t rot_bytes = (size_t)s_detect_w * s_detect_h * 2;
    s_rotated_detect_buf_size = ppa_align_size(rot_bytes);
    s_rotated_detect_buf = static_cast<uint8_t *>(
        heap_caps_aligned_alloc(
            PPA_BUFFER_ALIGNMENT, s_rotated_detect_buf_size,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_CACHE_ALIGNED | MALLOC_CAP_8BIT));
    if (!s_rotated_detect_buf) {
        ESP_LOGE(TAG, "DMA rotate buf alloc failed");
        release_rotated_runtime_resources();
        return ESP_ERR_NO_MEM;
    }
    ppa_client_config_t ppa_cfg = { .oper_type = PPA_OPERATION_SRM };
    esp_err_t ppa_init_ret = ppa_register_client(&ppa_cfg, &s_ppa_handle);
    s_ppa_mutex = xSemaphoreCreateMutex();
    if (ppa_init_ret != ESP_OK || !s_ppa_handle || !s_ppa_mutex) {
        ESP_LOGE(TAG, "PPA init failed for face preview/detect: %s",
                 esp_err_to_name(ppa_init_ret));
        release_rotated_runtime_resources();
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG,
             "Face buffers: %ux%u single-PPA (preview=%u detect=%u align=%u)",
             s_detect_w, s_detect_h,
             (unsigned)s_preview_buf_size,
             (unsigned)s_rotated_detect_buf_size,
             (unsigned)PPA_BUFFER_ALIGNMENT);
#else
    /* ── 4. WhoDetect: event-driven detection on unrotated frames ── */
    s_detect = new who::detect::WhoDetect("Detect",
        static_cast<who::frame_cap::WhoFrameCapNode *>(s_fetch_node));
    s_detect->set_model(s_detect_model);
    s_detect->set_detect_result_cb(on_detect_result);
#endif

    /* ── 5. WhoRecognitionCore (handles enroll/recognize/delete) ── */
#if !CFG_CAM_PREVIEW_ROTATE_90_CCW
    if (s_recognizer) {
        s_recog = new who::recognition::WhoRecognitionCore("Recognition", s_detect);
        s_recog->set_recognizer(s_recognizer);
        s_recog->set_recognition_result_cb(on_recognition_result);
        s_recog->set_detect_result_cb(on_recog_detect_result);
    }
#endif

#if !CFG_CAM_PREVIEW_ROTATE_90_CCW
    /* ── Run FetchNode for the optional non-rotated pipeline ── */
    std::vector<std::tuple<const configSTACK_DEPTH_TYPE, UBaseType_t, const BaseType_t>> fetch_args = {
        {4096, 2, 0}
    };
    s_frame_cap->run(fetch_args);
#endif

#if CFG_CAM_PREVIEW_ROTATE_90_CCW
    /* Model work stays in PSRAM-backed task memory; 32 KiB of internal stack
     * previously reduced TLS/UI headroom without improving inference. */
    BaseType_t detect_task_ret = xTaskCreatePinnedToCoreWithCaps(
        face_rotated_detect_task, "face_detect", 16384, nullptr, 2, &s_detect_task, 1,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (detect_task_ret != pdPASS) {
        ESP_LOGE(TAG,
                 "Rotated face-detect task create failed (internal=%u largest=%u psram=%u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        s_detect_task = nullptr;
        release_rotated_runtime_resources();
        return ESP_ERR_NO_MEM;
    }
#else
    s_detect->run(4096, 2, 1);
    if (s_recog) s_recog->run(4096, 2, 1);
#endif

    /* Preview owns each V4L2 frame through PPA on Core0. Detection only reads
     * a completed private copy on Core1. */
    BaseType_t ret = xTaskCreatePinnedToCoreWithCaps(
        face_preview_task, "face_preview", 4096, nullptr, 3,
        &s_preview_task, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Preview task create failed");
#if CFG_CAM_PREVIEW_ROTATE_90_CCW
        if (s_detect_task) {
            vTaskDeleteWithCaps(s_detect_task);
            s_detect_task = nullptr;
        }
        release_rotated_runtime_resources();
#endif
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Pipeline: LVGL/CameraPreview=Core0, Detect=Core1; detect=%dms preview=%dms",
             DETECT_ACTIVE_INTERVAL_MS, PREVIEW_INTERVAL_MS);
    return ESP_OK;
}

/* ══════════════════════════════════════════════════════════════════
 * Public API
 * ══════════════════════════════════════════════════════════════════ */

void face_recognizer_set_callback(face_result_cb_t cb) { s_cb = cb; }
void face_recognizer_feed_frame(const uint8_t *rgb565, uint32_t width, uint32_t height)
{
    (void)rgb565; (void)width; (void)height;
}

esp_err_t face_recognizer_verify(void)
{
    if (!face_recognizer_storage_ready() || !s_recognizer) return storage_unavailable();
    if (command_is_active()) {
        set_status_text("正在处理上一项操作，请稍候");
        return ESP_ERR_INVALID_STATE;
    }
    if (!face_db_has_users()) {
        set_status_text("暂无注册人脸");
        notify(FACE_NO_DATABASE, "", 0.0f);
        return ESP_ERR_NOT_FOUND;
    }
    if (!arm_pending_command(CMD_VERIFY, nullptr, nullptr)) {
        set_status_text("正在处理上一项操作，请稍候");
        return ESP_ERR_INVALID_STATE;
    }
#if !CFG_CAM_PREVIEW_ROTATE_90_CCW
    if (s_recog) {
        xEventGroupSetBits(s_recog->get_event_group(),
                           who::recognition::WhoRecognitionCore::RECOGNIZE);
    }
#endif
    ESP_LOGI(TAG, "Verify queued for P4 face pipeline");
    set_status_text("正在验证...");
    return ESP_OK;
}

esp_err_t face_recognizer_register(const char *name)
{
    if (!name || !name[0]) return ESP_ERR_INVALID_ARG;
    if (!face_recognizer_storage_ready() || !s_recognizer) return storage_unavailable();
    if (command_is_active()) {
        set_status_text("正在处理上一项操作，请稍候");
        return ESP_ERR_INVALID_STATE;
    }
    if (!arm_pending_command(CMD_REGISTER, name, nullptr)) {
        set_status_text("正在处理上一项操作，请稍候");
        return ESP_ERR_INVALID_STATE;
    }
#if !CFG_CAM_PREVIEW_ROTATE_90_CCW
    if (s_recog) {
        xEventGroupSetBits(s_recog->get_event_group(),
                           who::recognition::WhoRecognitionCore::ENROLL);
    }
#endif
    ESP_LOGI(TAG, "Enroll queued for P4 face pipeline: %s", name);
    set_status_text("正在注册...");
    return ESP_OK;
}

esp_err_t face_recognizer_list(void)
{
    if (!face_recognizer_storage_ready() || !s_recognizer) return storage_unavailable();
    if (command_is_active()) return ESP_ERR_INVALID_STATE;
    notify(FACE_USER_LIST, "", 0.0f);
    return ESP_OK;
}

esp_err_t face_recognizer_delete(const char *name)
{
    if (!name || !name[0]) return ESP_ERR_INVALID_ARG;
    if (!face_recognizer_storage_ready() || !s_recognizer) return storage_unavailable();
    if (command_is_active()) {
        set_status_text("正在处理上一项操作，请稍候");
        return ESP_ERR_INVALID_STATE;
    }
    int id = find_id_by_name(name);
    if (id < 0) {
        notify(FACE_DELETE_FAIL, name ? name : "", 0.0f);
        return ESP_ERR_NOT_FOUND;
    }
    claimed_command_t command = {};
    if (!arm_pending_command(CMD_DELETE, nullptr, nullptr) ||
        !claim_pending_command(CMD_DELETE, &command)) return ESP_ERR_INVALID_STATE;
    /* One deletion only: the previous code also signalled DELETE to a
     * second consumer, which could delete another feature in nonrotated mode. */
    xSemaphoreTake(s_face_db_mutex, portMAX_DELAY);
    esp_err_t ret = s_recognizer->delete_feat((uint16_t)id);
    if (ret == ESP_OK) {
        s_id_to_name.erase((uint16_t)id);
        if (!save_name_map()) ret = ESP_FAIL;
    }
    if (ret != ESP_OK) s_storage_error.store(ret, std::memory_order_release);
    xSemaphoreGive(s_face_db_mutex);
    if (!begin_command_completion(command)) return ESP_ERR_INVALID_STATE;
    if (ret == ESP_OK) {
        set_status_text("人脸已删除");
        notify(FACE_DELETED, name, 0.0f);
    } else {
        notify(FACE_DELETE_FAIL, name ? name : "", 0.0f);
        storage_unavailable();
    }
    finish_command_completion(command);
    return ret;
}

int face_recognizer_get_count(void)
{
    return face_recognizer_storage_ready() ? face_db_count() : 0;
}

void face_recognizer_cancel_pending(void)
{
    cancel_pending_action();
}
