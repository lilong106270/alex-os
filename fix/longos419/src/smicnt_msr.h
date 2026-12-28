#ifndef LONGOS_SMICNT_MSR_H
#define LONGOS_SMICNT_MSR_H
#include "types.h"
/* s212 IA32_SMI_COUNT claim (SMI counter): MSR 0x34, gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define SMICNT_MSR_ID 0x34u
static inline bool smicnt_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 smicnt_msr_lo(u64 v){ return (u32)v; }
static inline bool smicnt_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && smicnt_msr_gate(leaf1_edx);
}
bool smicnt_msr_init(void);
#endif
