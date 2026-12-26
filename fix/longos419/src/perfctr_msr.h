#ifndef LONGOS_PERFCTR_MSR_H
#define LONGOS_PERFCTR_MSR_H
#include "types.h"
/* s187 IA32_PERFEVTSEL0/PMC0 claim: MSR 0x186/0xC1, gated by
   CPUID leaf0A EAX version>=1 (s178 perfmon covered the leaf0A
   face, s186 perfglobal covered 0x38D/0x38E/0x38F).
   Read-only rdmsr. */
#define PERFCTR_EVTSEL_MSR_ID 0x186u
#define PERFCTR_PMC_MSR_ID 0xC1u
static inline bool perfctr_msr_gate(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 1u; }
static inline u32 perfctr_msr_en(u64 evtsel){ return (u32)((evtsel >> 22) & 1u); }
static inline u32 perfctr_msr_event(u64 evtsel){ return (u32)(evtsel & 0xFFu); }
static inline bool perfctr_msr_ok(u32 max_leaf, u32 leaf0a_eax, u64 evtsel, u64 pmc){
    (void)evtsel; (void)pmc;
    return max_leaf >= 0x0Au && perfctr_msr_gate(leaf0a_eax);
}
bool perfctr_msr_init(void);
#endif
