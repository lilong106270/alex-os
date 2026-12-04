#ifndef LONGOS_APIC_H
#define LONGOS_APIC_H
#include "types.h"
bool apic_init(u64 phys);
void apic_eoi(void);
u8 apic_id(void);
void apic_timer_init(u32 initial_count,u32 divide);
#endif
