#ifndef LONGOS_APERF_MSR_H
#define LONGOS_APERF_MSR_H
#include "types.h"
/* s210 IA32_APERF claim (actual performance counter): MSR 0xE8, gated by CPUID leaf1 EDX MSR bit5.
   leaf6 ECX bit0 (hw coordination feedback) is masked by KVM in guest; KVM still emulates the MSR read (hypothesis).
   Read-only rdmsr. */
#define APERF_MSR_ID 0xE8u
static inline bool aperf_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 aperf_msr_lo(u64 v){ return (u32)v; }
static inline bool aperf_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && aperf_msr_gate(leaf1_edx);
}
bool aperf_msr_init(void);
#endif
