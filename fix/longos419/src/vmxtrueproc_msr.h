#ifndef LONGOS_VMXTRUEPROC_MSR_H
#define LONGOS_VMXTRUEPROC_MSR_H
#include "types.h"
/* s208 IA32_VMX_TRUE_PROCBASED_CTLS claim (true processor-based controls): MSR 0x48E, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXTRUEPROC_MSR_ID 0x48Eu
static inline bool vmxtrueproc_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxtrueproc_msr_ctls(u64 v){ return (u32)v; }
static inline bool vmxtrueproc_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxtrueproc_msr_gate(leaf1_ecx);
}
bool vmxtrueproc_msr_init(void);
#endif
