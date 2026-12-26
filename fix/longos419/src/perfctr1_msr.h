#ifndef LONGOS_PERFCTR1_MSR_H
#define LONGOS_PERFCTR1_MSR_H
#include "types.h"
/* s190 IA32_PERFEVTSEL1/PMC1 claim: MSR 0x187/0xC2, gated by
   CPUID leaf0A EAX version>=1 and generic counter count>=2
   (s187 perfctr covered PERFEVTSEL0/PMC0 0x186/0xC1).
   Read-only rdmsr. */
#define PERFCTR1_EVTSEL_MSR_ID 0x187u
#define PERFCTR1_PMC_MSR_ID 0xC2u
static inline u32 perfctr1_msr_count(u32 leaf0a_eax){ return (leaf0a_eax >> 8) & 0xFFu; }
static inline bool perfctr1_msr_gate(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 1u && perfctr1_msr_count(leaf0a_eax) >= 2u; }
static inline u32 perfctr1_msr_en(u64 evtsel){ return (u32)((evtsel >> 22) & 1u); }
static inline u32 perfctr1_msr_event(u64 evtsel){ return (u32)(evtsel & 0xFFu); }
static inline bool perfctr1_msr_ok(u32 max_leaf, u32 leaf0a_eax, u64 evtsel, u64 pmc){
    (void)evtsel; (void)pmc;
    return max_leaf >= 0x0Au && perfctr1_msr_gate(leaf0a_eax);
}
bool perfctr1_msr_init(void);
#endif
