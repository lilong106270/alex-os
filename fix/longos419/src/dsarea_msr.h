#ifndef LONGOS_DSAREA_MSR_H
#define LONGOS_DSAREA_MSR_H
#include "types.h"
/* s203 IA32_DS_AREA claim (debug store base): MSR 0x600, gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define DSAREA_MSR_ID 0x600u
static inline bool dsarea_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u64 dsarea_msr_base(u64 v){ return v; }
static inline bool dsarea_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && dsarea_msr_gate(leaf1_edx);
}
bool dsarea_msr_init(void);
#endif
