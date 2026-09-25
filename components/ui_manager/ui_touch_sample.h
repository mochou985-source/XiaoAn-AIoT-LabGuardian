#pragma once
#include <stdint.h>
#include <stdbool.h>

#define UI_TOUCH_SAMPLE_TTL_US 150000
typedef struct {
    uint16_t x, y;
    bool pressed, valid;
    int64_t sampled_us;
} ui_touch_sample_t;

static inline bool ui_touch_sample_fresh(const ui_touch_sample_t *sample, int64_t now_us)
{
    return sample->valid && sample->sampled_us > 0 && now_us >= sample->sampled_us &&
           now_us - sample->sampled_us <= UI_TOUCH_SAMPLE_TTL_US;
}
