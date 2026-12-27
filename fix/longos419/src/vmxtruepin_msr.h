#ifndef LONGOS_VMXTRUEPIN_MSR_H
#define LONGOS_VMXTRUEPIN_MSR_H
#include "types.h"
/* s207 IA32_VMX_TRUE_PINBASED_CTLS claim (true pin-based controls): MSR 0x48D, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXTRUEPIN_MSR_ID 0x48Du
static inline bool vmxtruepin_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxtruepin_msr_ctls(u64 v){ return (u32)v; }
static inline bool vmxtruepin_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxtruepin_msr_gate(leaf1_ecx);
}
bool vmxtruepin_msr_init(void);
#endif
