#ifndef LONGOS_VMXTRUEENTRY_MSR_H
#define LONGOS_VMXTRUEENTRY_MSR_H
#include "types.h"
/* s208 IA32_VMX_TRUE_ENTRY_CTLS claim (true entry controls): MSR 0x490, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXTRUEENTRY_MSR_ID 0x490u
static inline bool vmxtrueentry_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxtrueentry_msr_ctls(u64 v){ return (u32)v; }
static inline bool vmxtrueentry_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxtrueentry_msr_gate(leaf1_ecx);
}
bool vmxtrueentry_msr_init(void);
#endif
