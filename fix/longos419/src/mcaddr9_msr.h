#ifndef LONGOS_MCADDR9_MSR_H
#define LONGOS_MCADDR9_MSR_H
#include "types.h"
/* s199 IA32_MC9_ADDR/MISC claim: MSR 0x426/0x427, gated by
   CPUID leaf1 EDX MCA bit14 (s187-s198 mcaddr covered MC0-MC7_ADDR/MISC,
   mcbank9 covered MC9_CTL/STATUS).
   Read-only rdmsr. */
#define MCADDR9_ADDR_MSR_ID 0x426u
#define MCADDR9_MISC_MSR_ID 0x427u
static inline bool mcaddr9_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcaddr9_msr_misc_valid(u64 misc){ return (u32)(misc >> 63); }
static inline bool mcaddr9_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 misc){
    (void)addr; (void)misc;
    return max_leaf >= 1u && mcaddr9_msr_gate(leaf1_edx);
}
bool mcaddr9_msr_init(void);
#endif
