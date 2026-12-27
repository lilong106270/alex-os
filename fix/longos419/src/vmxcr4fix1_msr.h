#ifndef LONGOS_VMXCR4FIX1_MSR_H
#define LONGOS_VMXCR4FIX1_MSR_H
#include "types.h"
/* s206 IA32_VMX_CR4_FIXED1 claim (CR4 fixed-0 bits): MSR 0x489, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXCR4FIX1_MSR_ID 0x489u
static inline bool vmxcr4fix1_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxcr4fix1_msr_fixed(u64 v){ return (u32)v; }
static inline bool vmxcr4fix1_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxcr4fix1_msr_gate(leaf1_ecx);
}
bool vmxcr4fix1_msr_init(void);
#endif
