#ifndef LONGOS_MCADDR7_MSR_H
#define LONGOS_MCADDR7_MSR_H
#include "types.h"
/* s198 IA32_MC7_ADDR/MISC claim: MSR 0x41e/0x41f, gated by
   CPUID leaf1 EDX MCA bit14 (s187/s196/s197 mcaddr covered MC0-MC4_ADDR/MISC,
   mcbank7 covered MC7_CTL/STATUS).
   Read-only rdmsr. */
#define MCADDR7_ADDR_MSR_ID 0x41eu
#define MCADDR7_MISC_MSR_ID 0x41fu
static inline bool mcaddr7_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcaddr7_msr_misc_valid(u64 misc){ return (u32)(misc >> 63); }
static inline bool mcaddr7_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 misc){
    (void)addr; (void)misc;
    return max_leaf >= 1u && mcaddr7_msr_gate(leaf1_edx);
}
bool mcaddr7_msr_init(void);
#endif
