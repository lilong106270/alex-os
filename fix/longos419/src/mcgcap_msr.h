#ifndef LONGOS_MCGCAP_MSR_H
#define LONGOS_MCGCAP_MSR_H
#include "types.h"
/* s182 IA32_MCG_CAP claim: MSR 0x179 bank count/CTL_P,
   gated by CPUID leaf1 EDX MCA bit14.
   Read-only rdmsr, never writes MSR. */
#define MCGCAP_MSR_ID 0x179u
static inline bool mcgcap_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcgcap_msr_count(u64 v){ return (u32)(v & 0xFFu); }
static inline bool mcgcap_msr_ctl_p(u64 v){ return (v & (1u << 8)) != 0; }
static inline bool mcgcap_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    return max_leaf >= 1u && mcgcap_msr_gate(leaf1_edx) && mcgcap_msr_count(v) >= 1u;
}
bool mcgcap_msr_init(void);
#endif
