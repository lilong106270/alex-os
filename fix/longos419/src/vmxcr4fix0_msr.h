#ifndef LONGOS_VMXCR4FIX0_MSR_H
#define LONGOS_VMXCR4FIX0_MSR_H
#include "types.h"
/* s206 IA32_VMX_CR4_FIXED0 claim (CR4 fixed-1 bits): MSR 0x488, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXCR4FIX0_MSR_ID 0x488u
static inline bool vmxcr4fix0_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxcr4fix0_msr_fixed(u64 v){ return (u32)v; }
static inline bool vmxcr4fix0_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxcr4fix0_msr_gate(leaf1_ecx);
}
bool vmxcr4fix0_msr_init(void);
#endif
