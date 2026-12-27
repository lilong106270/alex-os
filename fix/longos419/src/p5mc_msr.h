#ifndef LONGOS_P5MC_MSR_H
#define LONGOS_P5MC_MSR_H
#include "types.h"
/* s202 IA32_P5_MC_ADDR/TYPE claim: MSR 0x0/0x1 (legacy P5 machine
   check address/type), gated by CPUID leaf1 EDX MCA bit14.
   Replacement for smbase-msr: IA32_SMBASE rdmsr #GP under KVM
   (rig-diag1). Read-only rdmsr. */
#define P5MC_ADDR_MSR_ID 0x0u
#define P5MC_TYPE_MSR_ID 0x1u
static inline bool p5mc_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 14)) != 0; }
static inline u32 p5mc_msr_type(u64 v){ return (u32)(v & 0xFFu); }
static inline bool p5mc_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 addr, u64 type){
    (void)addr; (void)type;
    return max_leaf >= 1u && p5mc_msr_gate(leaf1_edx);
}
bool p5mc_msr_init(void);
#endif
