#ifndef LONGOS_TSCDEADLINE_MSR_H
#define LONGOS_TSCDEADLINE_MSR_H
#include "types.h"
/* s183 IA32_TSC_DEADLINE claim: MSR 0x6E0,
   gated by CPUID leaf1 ECX TSC-deadline bit24.
   Read-only rdmsr, never writes MSR. */
#define TSCDEADLINE_MSR_ID 0x6E0u
static inline bool tscdeadline_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 24)) != 0; }
static inline bool tscdeadline_msr_armed(u64 v){ return v != 0; }
static inline bool tscdeadline_msr_ok(u32 max_leaf, u32 leaf1_ecx){
    return max_leaf >= 1u && tscdeadline_msr_gate(leaf1_ecx);
}
bool tscdeadline_msr_init(void);
#endif
