#ifndef LONGOS_BIOSSIGN_MSR_H
#define LONGOS_BIOSSIGN_MSR_H
#include "types.h"
/* s202 IA32_BIOS_SIGN_ID claim: MSR 0x8B (microcode revision
   bits63:32), gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr. */
#define BIOSSIGN_MSR_ID 0x8Bu
static inline bool biossign_msr_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline u32 biossign_msr_rev(u64 v){ return (u32)(v >> 32); }
static inline bool biossign_msr_ok(u32 max_leaf, u32 leaf1_edx, u64 v){
    (void)v;
    return max_leaf >= 1u && biossign_msr_gate(leaf1_edx);
}
bool biossign_msr_init(void);
#endif
