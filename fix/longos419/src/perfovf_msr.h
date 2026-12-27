#ifndef LONGOS_PERFOVF_MSR_H
#define LONGOS_PERFOVF_MSR_H
#include "types.h"
/* s209 IA32_PERF_GLOBAL_OVF_CTRL claim (overflow control): MSR 0x390, gated by CPUID leaf1 EDX MSR bit5 + leaf0A version>=2 (qemu64 has no PMU: rdmsr #GP, o177-diag2).
   Read-only rdmsr. */
#define PERFOVF_MSR_ID 0x390u
static inline bool perfovf_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline bool perfovf_msr_ver_ok(u32 leaf0a_eax){ return (leaf0a_eax & 0xFFu) >= 2u; }
static inline u32 perfovf_msr_ovf(u64 v){ return (u32)v; }
static inline bool perfovf_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && perfovf_msr_gate(leaf1_edx);
}
bool perfovf_msr_init(void);
#endif
