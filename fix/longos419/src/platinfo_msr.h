#ifndef LONGOS_PLATINFO_MSR_H
#define LONGOS_PLATINFO_MSR_H
#include "types.h"
/* s203 MSR_PLATFORM_INFO claim (max non-turbo ratio bits15:8): MSR 0xCE, gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define PLATINFO_MSR_ID 0xCEu
static inline bool platinfo_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 platinfo_msr_ratio(u64 v){ return (u32)((v >> 8) & 0xFFull); }
static inline bool platinfo_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && platinfo_msr_gate(leaf1_edx);
}
bool platinfo_msr_init(void);
#endif
