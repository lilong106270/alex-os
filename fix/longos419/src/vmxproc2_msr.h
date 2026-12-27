#ifndef LONGOS_VMXPROC2_MSR_H
#define LONGOS_VMXPROC2_MSR_H
#include "types.h"
/* s207 IA32_VMX_PROCBASED_CTLS2 claim (secondary processor-based controls): MSR 0x48B, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXPROC2_MSR_ID 0x48Bu
static inline bool vmxproc2_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxproc2_msr_ctls(u64 v){ return (u32)v; }
static inline bool vmxproc2_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxproc2_msr_gate(leaf1_ecx);
}
bool vmxproc2_msr_init(void);
#endif
