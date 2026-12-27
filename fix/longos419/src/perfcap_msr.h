#ifndef LONGOS_PERFCAP_MSR_H
#define LONGOS_PERFCAP_MSR_H
#include "types.h"
/* s203 IA32_PERF_CAPABILITIES claim (LBR format bits5:0): MSR 0x345, gated by CPUID leaf1 EDX MSR bit5 + leaf0A version>=2 (qemu64 has no PMU: rdmsr #GP, o177-diag2).
   Read-only rdmsr. */
#define PERFCAP_MSR_ID 0x345u
static inline bool perfcap_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline bool perfcap_msr_ver_ok(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 2u; }
static inline u32 perfcap_msr_fmt(u64 v){ return (u32)(v & 0x3Full); }
static inline bool perfcap_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && perfcap_msr_gate(leaf1_edx);
}
bool perfcap_msr_init(void);
#endif
