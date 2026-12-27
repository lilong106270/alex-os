#ifndef LONGOS_VMXCR0FIX1_MSR_H
#define LONGOS_VMXCR0FIX1_MSR_H
#include "types.h"
/* s205 IA32_VMX_CR0_FIXED1 claim (CR0 fixed-0 bits): MSR 0x487, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXCR0FIX1_MSR_ID 0x487u
static inline bool vmxcr0fix1_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxcr0fix1_msr_fixed(u64 v){ return (u32)v; }
static inline bool vmxcr0fix1_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxcr0fix1_msr_gate(leaf1_ecx);
}
bool vmxcr0fix1_msr_init(void);
#endif
