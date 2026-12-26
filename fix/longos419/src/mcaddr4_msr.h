#ifndef LONGOS_MCADDR4_MSR_H
#define LONGOS_MCADDR4_MSR_H
#include "types.h"
/* s197 IA32_MC4_ADDR/MISC claim: MSR 0x412/0x413, gated by
   CPUID leaf1 EDX MCA bit14 (s187/s196 mcaddr covered MC0/MC1_ADDR/MISC,
   mcbank4 covered MC4_CTL/STATUS).
   Read-only rdmsr. */
#define MCADDR4_ADDR_MSR_ID 0x412u
#define MCADDR4_MISC_MSR_ID 0x413u
static inline bool mcaddr4_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcaddr4_msr_misc_valid(u64 misc){ return (u32)(misc >> 63); }
static inline bool mcaddr4_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 misc){
    (void)addr; (void)misc;
    return max_leaf >= 1u && mcaddr4_msr_gate(leaf1_edx);
}
bool mcaddr4_msr_init(void);
#endif
