#include "vision_review.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "cJSON.h"
#include <string.h>
#include <math.h>
static SemaphoreHandle_t lock;
static vision_review_snapshot_t state;
static int64_t captured_ms;
esp_err_t vision_review_init(void)
{
    if (!lock) lock = xSemaphoreCreateMutex();
    if (!lock) return ESP_ERR_NO_MEM;
    strlcpy(state.status, "waiting_platform", sizeof(state.status));
    return ESP_OK;
}
esp_err_t vision_review_accept_platform(const char *json)
{
    vision_review_result_t result;
    if (!lock || !vision_review_parse(json, &result)) return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_Parse(json);
    cJSON *age = cJSON_GetObjectItemCaseSensitive(root, "age_ms");
    cJSON *frame = cJSON_GetObjectItemCaseSensitive(root, "frame_id");
    bool ok = cJSON_IsNumber(age) && isfinite(age->valuedouble) && age->valuedouble >= 0 &&
        age->valuedouble < VISION_REVIEW_TTL_MS && cJSON_IsString(frame) &&
        frame->valuestring[0] && strlen(frame->valuestring) < sizeof(state.frame_id);
    if (!ok) { cJSON_Delete(root); return ESP_ERR_INVALID_ARG; }
    xSemaphoreTake(lock, portMAX_DELAY);
    state.result = result; state.valid = true; state.connected = true;
    ++state.result_id;
    captured_ms = esp_timer_get_time()/1000 - (int64_t)age->valuedouble;
    strlcpy(state.frame_id, frame->valuestring, sizeof(state.frame_id));
    strlcpy(state.status, "platform_reviewed", sizeof(state.status));
    xSemaphoreGive(lock); cJSON_Delete(root);
    return ESP_OK;
}
void vision_review_get(vision_review_snapshot_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!lock) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = state;
    int64_t age = esp_timer_get_time()/1000 - captured_ms;
    out->age_ms = state.valid && age >= 0 && age < UINT32_MAX ? (uint32_t)age : UINT32_MAX;
    out->valid = state.valid && out->age_ms < VISION_REVIEW_TTL_MS;
    out->connected = out->valid;
    if (!out->valid) {
        memset(&out->result, 0, sizeof(out->result));
        strlcpy(out->status, state.valid ? "expired" : "waiting_platform", sizeof(out->status));
    }
    xSemaphoreGive(lock);
}
esp_err_t vision_review_request(uint32_t id) { (void)id; return ESP_ERR_NOT_SUPPORTED; }
