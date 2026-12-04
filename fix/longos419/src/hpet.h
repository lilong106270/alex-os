#ifndef LONGOS_HPET_H
#define LONGOS_HPET_H
#include "types.h"
/* O36-5: HPET as the main clocksource. Timer 0 runs periodic 10 ms
   with FSB (MSI) delivery and drives sched_tick, replacing the LAPIC
   timer as the tick source when available; the LAPIC timer remains
   the fallback (apic_timer_start) when HPET/FSB is absent. */
bool hpet_clocksource_init(void);   /* true: HPET now drives the tick */
bool hpet_clocksource_active(void);
u64  hpet_counter(void);            /* raw main-counter value */
u64  hpet_per10(void);               /* main-counter units per 10 ms tick, 0 if HPET inactive */
u32  hpet_irq_count(void);
#endif
