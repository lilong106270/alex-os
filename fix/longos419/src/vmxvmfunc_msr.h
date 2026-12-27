#ifndef LONGOS_VMXVMFUNC_MSR_H
#define LONGOS_VMXVMFUNC_MSR_H
#include "types.h"
/* s209 IA32_VMX_VMFUNC claim (VMFUNC controls): MSR 0x491, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXVMFUNC_MSR_ID 0x491u
static inline bool vmxvmfunc_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxvmfunc_msr_ctls(u64 v){ return (u32)v; }
static inline bool vmxvmfunc_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxvmfunc_msr_gate(leaf1_ecx);
}
bool vmxvmfunc_msr_init(void);
#endif
