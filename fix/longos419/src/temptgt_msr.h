#ifndef LONGOS_TEMPTGT_MSR_H
#define LONGOS_TEMPTGT_MSR_H
#include "types.h"
/* s212 IA32_TEMPERATURE_TARGET claim (temperature target): MSR 0x1A2, gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define TEMPTGT_MSR_ID 0x1A2u
static inline bool temptgt_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 temptgt_msr_tjmax(u64 v){ return (u32)((v >> 16) & 0xFFu); }
static inline bool temptgt_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && temptgt_msr_gate(leaf1_edx);
}
bool temptgt_msr_init(void);
#endif
