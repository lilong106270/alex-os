#ifndef LONGOS_PERFCTR3_MSR_H
#define LONGOS_PERFCTR3_MSR_H
#include "types.h"
/* s192 IA32_PERFEVTSEL3/PMC3 claim: MSR 0x189/0xC4, gated by
   CPUID leaf0A EAX version>=1 and generic counter count>=4
   (s187 perfctr covered PERFEVTSEL0/PMC0 0x186/0xC1,
   s190 perfctr1 PERFEVTSEL1/PMC1 0x187/0xC2, s191 perfctr2 PERFEVTSEL2/PMC2 0x188/0xC3).
   Read-only rdmsr. */
#define PERFCTR3_EVTSEL_MSR_ID 0x189u
#define PERFCTR3_PMC_MSR_ID 0xC4u
static inline u32 perfctr3_msr_count(u32 leaf0a_eax){ return (leaf0a_eax >> 8) & 0xFFu; }
static inline bool perfctr3_msr_gate(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 1u && perfctr3_msr_count(leaf0a_eax) >= 4u; }
static inline u32 perfctr3_msr_en(u64 evtsel){ return (u32)((evtsel >> 22) & 1u); }
static inline u32 perfctr3_msr_event(u64 evtsel){ return (u32)(evtsel & 0xFFu); }
static inline bool perfctr3_msr_ok(u32 max_leaf, u32 leaf0a_eax, u64 evtsel, u64 pmc){
    (void)evtsel; (void)pmc;
    return max_leaf >= 0x0Au && perfctr3_msr_gate(leaf0a_eax);
}
bool perfctr3_msr_init(void);
#endif
