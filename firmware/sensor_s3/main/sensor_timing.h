#pragma once
#include <stdint.h>

/* vTaskDelay(N) can wake after only N-1 full tick periods because the call
 * may occur immediately before the next tick. Round up AND add that phase
 * allowance; pdMS_TO_TICKS alone rounds down on the current 100 Hz build. */
static inline uint32_t sensor_minimum_delay_ticks(uint32_t milliseconds, uint32_t tick_hz)
{
    return (uint32_t)(((uint64_t)milliseconds * tick_hz + 999U) / 1000U) + 1U;
}
