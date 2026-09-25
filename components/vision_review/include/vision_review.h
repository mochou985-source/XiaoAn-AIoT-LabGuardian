#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VISION_REVIEW_INTERVAL_MS 10000U
#define VISION_REVIEW_TTL_MS 30000U
typedef enum { REVIEW_UNCERTAIN, REVIEW_ATTENTION, REVIEW_NO_OBVIOUS_RISK } review_outcome_t;
typedef struct {
    review_outcome_t outcome;
    char summary[128], action[256];
} vision_review_result_t;
typedef struct {
    bool connected, busy, waiting_frame, valid;
    uint32_t age_ms, result_id, request_id;
    char frame_id[49];
    char status[24];
    vision_review_result_t result;
} vision_review_snapshot_t;
bool vision_review_parse(const char *text, vision_review_result_t *result);
esp_err_t vision_review_init(void);
esp_err_t vision_review_request(uint32_t request_id);
void vision_review_get(vision_review_snapshot_t *out);

/* Accepted platform evidence is advisory; it never calls an actuator. */
esp_err_t vision_review_accept_platform(const char *json);
