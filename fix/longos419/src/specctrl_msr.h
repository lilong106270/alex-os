#ifndef LONGOS_SPECCTRL_MSR_H
#define LONGOS_SPECCTRL_MSR_H
#include "types.h"
/* s181 IA32_SPEC_CTRL claim: MSR 0x48,
   gated by CPUID leaf7 sub0 EDX spec_ctrl bit26.
   Read-only rdmsr, never writes MSR. */
#define SPECCTRL_MSR_ID 0x48u
static inline bool specctrl_msr_gate(u32 leaf7_edx){ return (leaf7_edx & (1u << 26)) != 0; }
static inline bool specctrl_msr_ibrs(u64 v){ return (v & 1u) != 0; }
static inline bool specctrl_msr_ssbd(u64 v){ return (v & 4u) != 0; }
static inline bool specctrl_msr_ok(u32 max_leaf, u32 leaf7_edx){
    return max_leaf >= 7u && specctrl_msr_gate(leaf7_edx);
}
bool specctrl_msr_init(void);
#endif
