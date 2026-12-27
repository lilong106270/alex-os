#ifndef LONGOS_DEBUGCTL_MSR_H
#define LONGOS_DEBUGCTL_MSR_H
#include "types.h"
/* s202 IA32_DEBUGCTL claim: MSR 0x1D9 (LBR bit0, BTF bit1),
   gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define DEBUGCTL_MSR_ID 0x1D9u
static inline bool debugctl_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 debugctl_msr_lbr(u64 v){ return (u32)(v & 1u); }
static inline u32 debugctl_msr_btf(u64 v){ return (u32)((v >> 1) & 1u); }
static inline bool debugctl_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    return max_leaf >= 1u && debugctl_msr_gate(leaf1_edx) && (v >> 32) == 0;
}
bool debugctl_msr_init(void);
#endif
