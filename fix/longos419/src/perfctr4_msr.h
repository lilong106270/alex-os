#ifndef LONGOS_PERFCTR4_MSR_H
#define LONGOS_PERFCTR4_MSR_H
#include "types.h"
/* s193 IA32_PERFEVTSEL4/PMC4 claim: MSR 0x18A/0xC5, gated by
   CPUID leaf0A EAX version>=1 and generic counter count>=5
   (s187 perfctr covered PERFEVTSEL0/PMC0 0x186/0xC1,
   s190 perfctr1 PERFEVTSEL1/PMC1 0x187/0xC2, s191 perfctr2 PERFEVTSEL2/PMC2 0x188/0xC3, s192 perfctr3 PERFEVTSEL3/PMC3 0x189/0xC4).
   Read-only rdmsr. */
#define PERFCTR4_EVTSEL_MSR_ID 0x18Au
#define PERFCTR4_PMC_MSR_ID 0xC5u
static inline u32 perfctr4_msr_count(u32 leaf0a_eax){ return (leaf0a_eax >> 8) & 0xFFu; }
static inline bool perfctr4_msr_gate(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 1u && perfctr4_msr_count(leaf0a_eax) >= 5u; }
static inline u32 perfctr4_msr_en(u64 evtsel){ return (u32)((evtsel >> 22) & 1u); }
static inline u32 perfctr4_msr_event(u64 evtsel){ return (u32)(evtsel & 0xFFu); }
static inline bool perfctr4_msr_ok(u32 max_leaf, u32 leaf0a_eax, u64 evtsel, u64 pmc){
    (void)evtsel; (void)pmc;
    return max_leaf >= 0x0Au && perfctr4_msr_gate(leaf0a_eax);
}
bool perfctr4_msr_init(void);
#endif
