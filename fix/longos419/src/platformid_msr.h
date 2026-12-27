#ifndef LONGOS_PLATFORMID_MSR_H
#define LONGOS_PLATFORMID_MSR_H
#include "types.h"
/* s201 IA32_PLATFORM_ID claim: MSR 0x17 (platform id bits52:50),
   gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define PLATFORMID_MSR_ID 0x17u
static inline bool platformid_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 platformid_msr_plat(u64 v){ return (u32)((v >> 50) & 7u); }
static inline bool platformid_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && platformid_msr_gate(leaf1_edx);
}
bool platformid_msr_init(void);
#endif
