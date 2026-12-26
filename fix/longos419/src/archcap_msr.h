#ifndef LONGOS_ARCHCAP_MSR_H
#define LONGOS_ARCHCAP_MSR_H
#include "types.h"
/* s180 IA32_ARCH_CAPABILITIES claim: MSR 0x10A,
   gated by CPUID leaf7 sub0 EDX arch_cap bit29.
   Read-only rdmsr, never writes MSR. */
#define ARCHCAP_MSR_ID 0x10Au
static inline bool archcap_msr_gate(u32 leaf7_edx){ return (leaf7_edx & (1u << 29)) != 0; }
static inline bool archcap_msr_rdcl_no(u64 v){ return (v & 1u) != 0; }
static inline bool archcap_msr_ok(u32 max_leaf, u32 leaf7_edx, u64 v){
    return max_leaf >= 7u && archcap_msr_gate(leaf7_edx) && v != 0u;
}
bool archcap_msr_init(void);
#endif
