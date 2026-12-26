#ifndef LONGOS_MCGCTL_MSR_H
#define LONGOS_MCGCTL_MSR_H
#include "types.h"
/* s184 IA32_MCG_CTL claim: MSR 0x17B machine-check control,
   gated by CPUID leaf1 EDX MCA bit14 (s182 MCG_CAP ctl_p=1,
   s183 covered MCG_STATUS 0x17A). Read-only rdmsr. */
#define MCGCTL_MSR_ID 0x17Bu
static inline bool mcgctl_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline bool mcgctl_msr_bit0(u64 v){ return (v & 1u) != 0; }
static inline bool mcgctl_msr_ok(u32 max_leaf, u32 leaf1_edx){
    return max_leaf >= 1u && mcgctl_msr_gate(leaf1_edx);
}
bool mcgctl_msr_init(void);
#endif
