#ifndef LONGOS_VMXTRUEEXIT_MSR_H
#define LONGOS_VMXTRUEEXIT_MSR_H
#include "types.h"
/* s208 IA32_VMX_TRUE_EXIT_CTLS claim (true exit controls): MSR 0x48F, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXTRUEEXIT_MSR_ID 0x48Fu
static inline bool vmxtrueexit_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxtrueexit_msr_ctls(u64 v){ return (u32)v; }
static inline bool vmxtrueexit_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxtrueexit_msr_gate(leaf1_ecx);
}
bool vmxtrueexit_msr_init(void);
#endif
