#ifndef LONGOS_LBRTOS_MSR_H
#define LONGOS_LBRTOS_MSR_H
#include "types.h"
/* s212 IA32_LBR_TOS claim (LBR stack top): MSR 0x1C9, gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define LBRTOS_MSR_ID 0x1C9u
static inline bool lbrtos_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 lbrtos_msr_tos(u64 v){ return (u32)(v & 0x3Fu); }
static inline bool lbrtos_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && lbrtos_msr_gate(leaf1_edx);
}
bool lbrtos_msr_init(void);
#endif
