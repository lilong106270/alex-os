#ifndef LONGOS_KVMSYS_MSR_H
#define LONGOS_KVMSYS_MSR_H
#include "types.h"
/* s216 MSR_KVM_SYSTEM_TIME_NEW claim: MSR 0x4b564d01, gated by KVM
   CPUID signature (leaf 0x40000000) + CLOCKSOURCE2 bit3 of leaf
   0x40000001 EAX. Read-only rdmsr; value is the guest-set GPA|enable
   of the pvclock structure (0 when never set). */
#define KVMSYS_MSR_ID 0x4b564d01u
static inline bool kvmsys_msr_sig_ok(u32 ebx, u32 ecx, u32 edx){
    return ebx == 0x4B4D564Bu && ecx == 0x564B4D56u && edx == 0x0000004Du;
}
static inline bool kvmsys_msr_gate(u32 feat){ return (feat & (1u << 3)) != 0; }
static inline bool kvmsys_msr_ok(u32 max_hv, u32 ebx, u32 ecx, u32 edx, u32 feat, u64 v){
    (void)v;
    return max_hv >= 0x40000001u && max_hv < 0x40000100u &&
           kvmsys_msr_sig_ok(ebx, ecx, edx) && kvmsys_msr_gate(feat);
}
bool kvmsys_msr_init(void);
#endif
