#include "guardian_core.h"
#include <assert.h>
#include <stdio.h>
#include <math.h>
static const guard_config_t config = {50,2800,1500,500,8000,10000};
static guard_sample_t sample(int64_t t) {
    guard_sample_t s = {.temperature=25,.humidity=55,.smoke_raw=1000,
        .eco2_ppm=500,.tvoc_ppb=80,.mask=GUARD_ALL,.quality_ok=true,.received_ms=t}; return s;
}
int main(void) {
    guardian_core_t g;
    guardian_core_init(&g,&config);
    guardian_core_tick(&g,0);
    assert(g.status==GUARD_UNKNOWN && g.quality==GUARD_MISSING);
    guard_sample_t s=sample(1);
    assert(guardian_core_accept(&g,&s));
    assert(g.status==GUARD_NORMAL);
    guardian_core_tick(&g,8002);
    assert(g.quality==GUARD_STALE && g.status==GUARD_UNKNOWN);
    s=sample(9000); s.mask=GUARD_TEMP; s.temperature=60;
    assert(guardian_core_accept(&g,&s));
    assert(g.status==GUARD_DANGER && g.pending==1 && g.quality==GUARD_PARTIAL);
    guardian_core_acknowledge(&g);
    assert(!guardian_core_reset(&g));
    guardian_core_tick(&g,30000);
    assert(g.status==GUARD_DANGER && !g.events[0].recovered);
    s=sample(30001); assert(guardian_core_accept(&g,&s));
    s.received_ms=35000; assert(guardian_core_accept(&g,&s));
    s.received_ms=40002; assert(guardian_core_accept(&g,&s));
    assert(g.events[0].recovered && g.status==GUARD_DANGER);
    assert(guardian_core_reset(&g));
    s=sample(41000); s.temperature=NAN; assert(!guardian_core_accept(&g,&s));
    s=sample(42000); s.smoke_raw=5000; assert(!guardian_core_accept(&g,&s));
    s=sample(43000); s.quality_ok=false; assert(guardian_core_accept(&g,&s));
    assert(g.status==GUARD_UNKNOWN);
    s=sample(44000); s.smoke_raw=3000; assert(guardian_core_accept(&g,&s));
    assert(!guardian_core_accept(&g,&s)); /* duplicate */
    s=sample(44001); s.mask=GUARD_TEMP; assert(guardian_core_accept(&g,&s));
    guardian_core_tick(&g,55000);
    assert(!g.events[1].recovered && !guardian_core_reset(&g));
    /* Heartbeats while all channels warm/fail must replace old readings,
     * advance the accepted-frame indicator, and preserve a latched alarm. */
    uint32_t count=g.sample_count;
    s=sample(56000); s.mask=0; s.source_sequence=19; s.source_sequence_valid=true;
    s.source_warmup_pct=25; s.source_warmup_valid=true;
    assert(guardian_core_accept(&g,&s));
    assert(g.sample_count==count+1 && g.sample.mask==0 && g.quality==GUARD_PARTIAL);
    assert(g.sample.source_sequence==19 && g.sample.source_warmup_pct==25);
    assert(g.events[1].latched && !g.events[1].recovered && !guardian_core_reset(&g));
    assert(!guardian_core_accept(&g,&s) && g.sample_count==count+1);
    guardian_core_tick(&g,64001);
    assert(g.quality==GUARD_STALE && g.sample_count==count+1);
    puts("guardian_core: missing/stale/partial/threshold/latch/ack/recovery/invalid/duplicate PASS");
}
