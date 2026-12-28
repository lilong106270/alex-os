#ifndef LONGOS_FLEXRATIO_MSR_H
#define LONGOS_FLEXRATIO_MSR_H
#include "types.h"
/* s212 IA32_FLEX_RATIO claim (flex ratio): MSR 0x194, gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define FLEXRATIO_MSR_ID 0x194u
static inline bool flexratio_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 flexratio_msr_ratio(u64 v){ return (u32)((v >> 8) & 0xFFu); }
static inline u32 flexratio_msr_en(u64 v){ return (u32)((v >> 16) & 1u); }
static inline bool flexratio_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && flexratio_msr_gate(leaf1_edx);
}
bool flexratio_msr_init(void);
#endif
