#ifndef LONGOS_MCADDR1_MSR_H
#define LONGOS_MCADDR1_MSR_H
#include "types.h"
/* s196 IA32_MC1_ADDR/MISC claim: MSR 0x406/0x407, gated by
   CPUID leaf1 EDX MCA bit14 (s187 mcaddr covered MC0_ADDR/MISC
   0x402/0x403, s188 mcbank1 covered MC1_CTL/STATUS 0x404/0x405).
   Read-only rdmsr. */
#define MCADDR1_ADDR_MSR_ID 0x406u
#define MCADDR1_MISC_MSR_ID 0x407u
static inline bool mcaddr1_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcaddr1_msr_misc_valid(u64 misc){ return (u32)(misc >> 63); }
static inline bool mcaddr1_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 misc){
    (void)addr; (void)misc;
    return max_leaf >= 1u && mcaddr1_msr_gate(leaf1_edx);
}
bool mcaddr1_msr_init(void);
#endif
