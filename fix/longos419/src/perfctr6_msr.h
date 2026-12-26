#ifndef LONGOS_PERFCTR6_MSR_H
#define LONGOS_PERFCTR6_MSR_H
#include "types.h"
/* s195 IA32_PERFEVTSEL6/PMC6 claim: MSR 0x18C/0xC7, gated by
   CPUID leaf0A EAX version>=1 and generic counter count>=7
   (s187 perfctr covered PERFEVTSEL0/PMC0 0x186/0xC1,
   s190 perfctr1 PERFEVTSEL1/PMC1 0x187/0xC2, s191 perfctr2 PERFEVTSEL2/PMC2 0x188/0xC3, s192 perfctr3 PERFEVTSEL3/PMC3 0x189/0xC4, s193 perfctr4 PERFEVTSEL4/PMC4 0x18A/0xC5, s194 perfctr5 PERFEVTSEL5/PMC5 0x18B/0xC6).
   Read-only rdmsr. */
#define PERFCTR6_EVTSEL_MSR_ID 0x18Cu
#define PERFCTR6_PMC_MSR_ID 0xC7u
static inline u32 perfctr6_msr_count(u32 leaf0a_eax){ return (leaf0a_eax >> 8) & 0xFFu; }
static inline bool perfctr6_msr_gate(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 1u && perfctr6_msr_count(leaf0a_eax) >= 7u; }
static inline u32 perfctr6_msr_en(u64 evtsel){ return (u32)((evtsel >> 22) & 1u); }
static inline u32 perfctr6_msr_event(u64 evtsel){ return (u32)(evtsel & 0xFFu); }
static inline bool perfctr6_msr_ok(u32 max_leaf, u32 leaf0a_eax, u64 evtsel, u64 pmc){
    (void)evtsel; (void)pmc;
    return max_leaf >= 0x0Au && perfctr6_msr_gate(leaf0a_eax);
}
bool perfctr6_msr_init(void);
#endif
