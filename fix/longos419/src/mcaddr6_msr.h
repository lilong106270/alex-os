#ifndef LONGOS_MCADDR6_MSR_H
#define LONGOS_MCADDR6_MSR_H
#include "types.h"
/* s198 IA32_MC6_ADDR/MISC claim: MSR 0x41a/0x41b, gated by
   CPUID leaf1 EDX MCA bit14 (s187/s196/s197 mcaddr covered MC0-MC4_ADDR/MISC,
   mcbank6 covered MC6_CTL/STATUS).
   Read-only rdmsr. */
#define MCADDR6_ADDR_MSR_ID 0x41au
#define MCADDR6_MISC_MSR_ID 0x41bu
static inline bool mcaddr6_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcaddr6_msr_misc_valid(u64 misc){ return (u32)(misc >> 63); }
static inline bool mcaddr6_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 misc){
    (void)addr; (void)misc;
    return max_leaf >= 1u && mcaddr6_msr_gate(leaf1_edx);
}
bool mcaddr6_msr_init(void);
#endif
