#ifndef LONGOS_MCADDR_MSR_H
#define LONGOS_MCADDR_MSR_H
#include "types.h"
/* s187 IA32_MC0_ADDR/MISC claim: MSR 0x402/0x403, gated by
   CPUID leaf1 EDX MCA bit14 (s186 mcbank covered MC0_CTL/STATUS
   0x400/0x401). Read-only rdmsr. */
#define MCADDR_ADDR_MSR_ID 0x402u
#define MCADDR_MISC_MSR_ID 0x403u
static inline bool mcaddr_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 mcaddr_msr_misc_valid(u64 misc){ return (u32)(misc >> 63); }
static inline bool mcaddr_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 misc){
    (void)addr; (void)misc;
    return max_leaf >= 1u && mcaddr_msr_gate(leaf1_edx);
}
bool mcaddr_msr_init(void);
#endif
