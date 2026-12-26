#ifndef LONGOS_MCBANK_MSR_H
#define LONGOS_MCBANK_MSR_H
#include "types.h"
/* s186 IA32_MC0_CTL/STATUS claim: MSR 0x400/0x401, gated by
   CPUID leaf1 EDX MCA bit14 (s182 MCG_CAP, s183 MCG_STATUS,
   s184 MCG_CTL covered the global face). Read-only rdmsr. */
#define MCBANK_CTL_MSR_ID 0x400u
#define MCBANK_STATUS_MSR_ID 0x401u
static inline bool mcbank_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcbank_msr_valid(u64 status){ return (u32)(status >> 63); }
static inline bool mcbank_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 ctl, u64 status){
    (void)ctl; (void)status;
    return max_leaf >= 1u && mcbank_msr_gate(leaf1_edx);
}
bool mcbank_msr_init(void);
#endif
