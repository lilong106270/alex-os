#ifndef LONGOS_VMXENTRY_MSR_H
#define LONGOS_VMXENTRY_MSR_H
#include "types.h"
/* s204 IA32_VMX_ENTRY_CTLS claim (VM-entry controls): MSR 0x484, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXENTRY_MSR_ID 0x484u
static inline bool vmxentry_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxentry_msr_ctls(u64 v){ return (u32)v; }
static inline bool vmxentry_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxentry_msr_gate(leaf1_ecx);
}
bool vmxentry_msr_init(void);
#endif
