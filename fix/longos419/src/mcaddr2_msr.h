#ifndef LONGOS_MCADDR2_MSR_H
#define LONGOS_MCADDR2_MSR_H
#include "types.h"
/* s197 IA32_MC2_ADDR/MISC claim: MSR 0x40a/0x40b, gated by
   CPUID leaf1 EDX MCA bit14 (s187/s196 mcaddr covered MC0/MC1_ADDR/MISC,
   mcbank2 covered MC2_CTL/STATUS).
   Read-only rdmsr. */
#define MCADDR2_ADDR_MSR_ID 0x40Au
#define MCADDR2_MISC_MSR_ID 0x40Bu
static inline bool mcaddr2_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcaddr2_msr_misc_valid(u64 misc){ return (u32)(misc >> 63); }
static inline bool mcaddr2_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 misc){
    (void)addr; (void)misc;
    return max_leaf >= 1u && mcaddr2_msr_gate(leaf1_edx);
}
bool mcaddr2_msr_init(void);
#endif
