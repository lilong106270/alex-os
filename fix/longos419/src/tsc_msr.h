#ifndef LONGOS_TSC_MSR_H
#define LONGOS_TSC_MSR_H
#include "types.h"
/* s185 IA32_TIME_STAMP_COUNTER claim: MSR 0x10, gated by CPUID
   leaf1 EDX TSC bit4 (s170 tsc_face read rdtsc only, never the
   MSR). Read-only rdmsr, never writes MSR. */
#define TSC_MSR_ID 0x10u
static inline bool tsc_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 4)) != 0; }
static inline bool tsc_msr_advances(u64 v1, u64 v2){ return v2 > v1; }
static inline bool tsc_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v1, u64 v2){
    return max_leaf >= 1u && tsc_msr_gate(leaf1_edx) &&
           tsc_msr_advances(v1, v2);
}
bool tsc_msr_init(void);
#endif
