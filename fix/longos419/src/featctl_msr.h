#ifndef LONGOS_FEATCTL_MSR_H
#define LONGOS_FEATCTL_MSR_H
#include "types.h"
/* s201 IA32_FEATURE_CONTROL claim: MSR 0x3A (lock bit0,
   VMXON outside SMX bit2), gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define FEATCTL_MSR_ID 0x3Au
static inline bool featctl_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 featctl_msr_lock(u64 v){ return (u32)(v & 1u); }
static inline u32 featctl_msr_vmxon(u64 v){ return (u32)((v >> 2) & 1u); }
static inline bool featctl_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    return max_leaf >= 1u && featctl_msr_gate(leaf1_ecx) && (v >> 32) == 0;
}
bool featctl_msr_init(void);
#endif
