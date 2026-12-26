#ifndef LONGOS_PERFCTR5_MSR_H
#define LONGOS_PERFCTR5_MSR_H
#include "types.h"
/* s194 IA32_PERFEVTSEL5/PMC5 claim: MSR 0x18B/0xC6, gated by
   CPUID leaf0A EAX version>=1 and generic counter count>=6
   (s187 perfctr covered PERFEVTSEL0/PMC0 0x186/0xC1,
   s190 perfctr1 PERFEVTSEL1/PMC1 0x187/0xC2, s191 perfctr2 PERFEVTSEL2/PMC2 0x188/0xC3, s192 perfctr3 PERFEVTSEL3/PMC3 0x189/0xC4, s193 perfctr5 PERFEVTSEL4/PMC4 0x18A/0xC5).
   Read-only rdmsr. */
#define PERFCTR5_EVTSEL_MSR_ID 0x18Bu
#define PERFCTR5_PMC_MSR_ID 0xC6u
static inline u32 perfctr5_msr_count(u32 leaf0a_eax){ return (leaf0a_eax >> 8) & 0xFFu; }
static inline bool perfctr5_msr_gate(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 1u && perfctr5_msr_count(leaf0a_eax) >= 6u; }
static inline u32 perfctr5_msr_en(u64 evtsel){ return (u32)((evtsel >> 22) & 1u); }
static inline u32 perfctr5_msr_event(u64 evtsel){ return (u32)(evtsel & 0xFFu); }
static inline bool perfctr5_msr_ok(u32 max_leaf, u32 leaf0a_eax, u64 evtsel, u64 pmc){
    (void)evtsel; (void)pmc;
    return max_leaf >= 0x0Au && perfctr5_msr_gate(leaf0a_eax);
}
bool perfctr5_msr_init(void);
#endif
