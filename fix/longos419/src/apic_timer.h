#ifndef LONGOS_APIC_TIMER_H
#define LONGOS_APIC_TIMER_H
#include "types.h"
void apic_timer_calibrate(void);
void apic_timer_start(void);
u32 apic_timer_ticks_per_ms(void);
#endif
