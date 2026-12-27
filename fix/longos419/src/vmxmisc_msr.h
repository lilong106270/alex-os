#ifndef LONGOS_VMXMISC_MSR_H
#define LONGOS_VMXMISC_MSR_H
#include "types.h"
/* s205 IA32_VMX_MISC claim (miscellaneous data): MSR 0x485, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXMISC_MSR_ID 0x485u
static inline bool vmxmisc_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxmisc_msr_misc(u64 v){ return (u32)v; }
static inline bool vmxmisc_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxmisc_msr_gate(leaf1_ecx);
}
bool vmxmisc_msr_init(void);
#endif
