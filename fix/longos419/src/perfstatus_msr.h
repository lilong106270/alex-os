#ifndef LONGOS_PERFSTATUS_MSR_H
#define LONGOS_PERFSTATUS_MSR_H
#include "types.h"
/* s203 IA32_PERF_STATUS claim (current perf state bits15:0): MSR 0x198, gated by CPUID leaf1 EDX MSR bit5 + ECX EIST bit7.
   Read-only rdmsr. */
#define PERFSTATUS_MSR_ID 0x198u
static inline bool perfstatus_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline bool perfstatus_msr_eist(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 7)) != 0; }
static inline u32 perfstatus_msr_state(u64 v){ return (u32)(v & 0xFFFFull); }
static inline bool perfstatus_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && perfstatus_msr_gate(leaf1_edx);
}
bool perfstatus_msr_init(void);
#endif
