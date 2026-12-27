#ifndef LONGOS_MCADDR8_MSR_H
#define LONGOS_MCADDR8_MSR_H
#include "types.h"
/* s199 IA32_MC8_ADDR/MISC claim: MSR 0x422/0x423, gated by
   CPUID leaf1 EDX MCA bit14 (s187-s198 mcaddr covered MC0-MC7_ADDR/MISC,
   mcbank8 covered MC8_CTL/STATUS).
   Read-only rdmsr. */
#define MCADDR8_ADDR_MSR_ID 0x422u
#define MCADDR8_MISC_MSR_ID 0x423u
static inline bool mcaddr8_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcaddr8_msr_misc_valid(u64 misc){ return (u32)(misc >> 63); }
static inline bool mcaddr8_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 misc){
    (void)addr; (void)misc;
    return max_leaf >= 1u && mcaddr8_msr_gate(leaf1_edx);
}
bool mcaddr8_msr_init(void);
#endif
