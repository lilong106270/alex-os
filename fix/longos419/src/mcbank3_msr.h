#ifndef LONGOS_MCBANK3_MSR_H
#define LONGOS_MCBANK3_MSR_H
#include "types.h"
/* s190 IA32_MC3_CTL/STATUS claim: MSR 0x40C/0x40D, gated by
   CPUID leaf1 EDX MCA bit14 (s186 mcbank covered MC0 0x400/0x401,
   s188 mcbank1 MC1 0x404/0x405, s189 mcbank2 MC2 0x408/0x409). Read-only rdmsr. */
#define MCBANK3_CTL_MSR_ID 0x40Cu
#define MCBANK3_STATUS_MSR_ID 0x40Du
static inline bool mcbank3_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcbank3_msr_valid(u64 status){ return (u32)(status >> 63); }
static inline bool mcbank3_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 ctl, u64 status){
    (void)ctl; (void)status;
    return max_leaf >= 1u && mcbank3_msr_gate(leaf1_edx);
}
bool mcbank3_msr_init(void);
#endif
