#ifndef LONGOS_VMXPIN_MSR_H
#define LONGOS_VMXPIN_MSR_H
#include "types.h"
/* s203 IA32_VMX_PINBASED_CTLS claim (pin-based controls): MSR 0x481, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXPIN_MSR_ID 0x481u
static inline bool vmxpin_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxpin_msr_ctls(u64 v){ return (u32)v; }
static inline bool vmxpin_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxpin_msr_gate(leaf1_ecx);
}
bool vmxpin_msr_init(void);
#endif
