#ifndef LONGOS_MCBANK2_MSR_H
#define LONGOS_MCBANK2_MSR_H
#include "types.h"
/* s189 IA32_MC2_CTL/STATUS claim: MSR 0x408/0x409, gated by
   CPUID leaf1 EDX MCA bit14 (s186 mcbank covered MC0 0x400/0x401,
   s188 mcbank1 covered MC1 0x404/0x405). Read-only rdmsr. */
#define MCBANK2_CTL_MSR_ID 0x408u
#define MCBANK2_STATUS_MSR_ID 0x409u
static inline bool mcbank2_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcbank2_msr_valid(u64 status){ return (u32)(status >> 63); }
static inline bool mcbank2_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 ctl, u64 status){
    (void)ctl; (void)status;
    return max_leaf >= 1u && mcbank2_msr_gate(leaf1_edx);
}
bool mcbank2_msr_init(void);
#endif
