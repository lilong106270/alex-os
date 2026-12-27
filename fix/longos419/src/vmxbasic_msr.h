#ifndef LONGOS_VMXBASIC_MSR_H
#define LONGOS_VMXBASIC_MSR_H
#include "types.h"
/* s203 IA32_VMX_BASIC claim (VMCS revision bits30:0): MSR 0x480, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXBASIC_MSR_ID 0x480u
static inline bool vmxbasic_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxbasic_msr_rev(u64 v){ return (u32)(v & 0x7FFFFFFFull); }
static inline bool vmxbasic_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxbasic_msr_gate(leaf1_ecx);
}
bool vmxbasic_msr_init(void);
#endif
