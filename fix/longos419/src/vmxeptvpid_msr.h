#ifndef LONGOS_VMXEPTVPID_MSR_H
#define LONGOS_VMXEPTVPID_MSR_H
#include "types.h"
/* s207 IA32_VMX_EPT_VPID_CAP claim (EPT/VPID capability): MSR 0x48C, gated by CPUID leaf1 ECX VMX bit5.
   Read-only rdmsr. */
#define VMXEPTVPID_MSR_ID 0x48Cu
static inline bool vmxeptvpid_msr_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 5)) != 0; }
static inline u32 vmxeptvpid_msr_cap(u64 v){ return (u32)v; }
static inline bool vmxeptvpid_msr_ok(u32 max_leaf, u32 leaf1_ecx, u64 v){
    (void)v;
    return max_leaf >= 1u && vmxeptvpid_msr_gate(leaf1_ecx);
}
bool vmxeptvpid_msr_init(void);
#endif
