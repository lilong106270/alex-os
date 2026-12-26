#ifndef LONGOS_MCBANK1_MSR_H
#define LONGOS_MCBANK1_MSR_H
#include "types.h"
/* s188 IA32_MC1_CTL/STATUS claim: MSR 0x404/0x405, gated by
   CPUID leaf1 EDX MCA bit14 (s186 mcbank covered MC0_CTL/STATUS
   0x400/0x401, s187 mcaddr covered MC0_ADDR/MISC).
   Read-only rdmsr. */
#define MCBANK1_CTL_MSR_ID 0x404u
#define MCBANK1_STATUS_MSR_ID 0x405u
static inline bool mcbank1_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcbank1_msr_valid(u64 status){ return (u32)(status >> 63); }
static inline bool mcbank1_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 ctl, u64 status){
    (void)ctl; (void)status;
    return max_leaf >= 1u && mcbank1_msr_gate(leaf1_edx);
}
bool mcbank1_msr_init(void);
#endif
