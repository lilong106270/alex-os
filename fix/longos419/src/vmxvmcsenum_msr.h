#ifndef LONGOS_VMXVMCSENUM_MSR_H
#define LONGOS_VMXVMCSENUM_MSR_H
#include "types.h"
/* s206 IA32_VMX_VMCS_ENUM claim (max VMCS index): MSR 0x48A, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXVMCSENUM_MSR_ID 0x48Au
static inline bool vmxvmcsenum_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxvmcsenum_msr_enum(u64 v){ return (u32)(v & 0xFFFFu); }
static inline bool vmxvmcsenum_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxvmcsenum_msr_gate(leaf1_ecx);
}
bool vmxvmcsenum_msr_init(void);
#endif
