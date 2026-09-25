#include "sensor_timing.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    /* Test the production conversion against the worst FreeRTOS tick phase,
     * including rates that do not divide 1000. No I2C or hardware is accessed. */
    const unsigned rates[] = {100, 128, 250, 1000};
    const unsigned waits[] = {1, 10, 12, 15, 20, 220};
    for (unsigned r=0; r<sizeof(rates)/sizeof(rates[0]); ++r) {
        for (unsigned w=0; w<sizeof(waits)/sizeof(waits[0]); ++w) {
            uint32_t ticks=sensor_minimum_delay_ticks(waits[w],rates[r]);
            assert((uint64_t)(ticks-1)*1000 >= (uint64_t)waits[w]*rates[r]);
        }
    }
    assert(sensor_minimum_delay_ticks(12,100)==3);
    assert(sensor_minimum_delay_ticks(10,100)==2);
    /* Original 15ms -> one tick at 100Hz cannot satisfy a 12ms minimum. */
    unsigned old_ticks=15*100/1000;
    assert(old_ticks==1 && (old_ticks-1)*1000 < 12*100);
    puts("PASS: SGP30 maximum command delays survive tick rounding and phase");
    return 0;
}
