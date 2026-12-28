#ifndef LONGOS_KVMWALL_MSR_H
#define LONGOS_KVMWALL_MSR_H
#include "types.h"
/* s215 MSR_KVM_WALL_CLOCK_NEW claim: MSR 0x4b564d00, gated by KVM
   CPUID signature (leaf 0x40000000) + CLOCKSOURCE2 bit3 of leaf
   0x40000001 EAX. Read-only rdmsr; value is the guest-set GPA of the
   wall clock structure (0 when never set). */
#define KVMWALL_MSR_ID 0x4b564d00u
static inline bool kvmwall_msr_sig_ok(u32 ebx, u32 ecx, u32 edx){
    return ebx == 0x4B4D564Bu && ecx == 0x564B4D56u && edx == 0x0000004Du;
}
static inline bool kvmwall_msr_gate(u32 feat){ return (feat & (1u << 3)) != 0; }
static inline bool kvmwall_msr_ok(u32 max_hv, u32 ebx, u32 ecx, u32 edx, u32 feat, u64 v){
    (void)v;
    return max_hv >= 0x40000001u && max_hv < 0x40000100u &&
           kvmwall_msr_sig_ok(ebx, ecx, edx) && kvmwall_msr_gate(feat);
}
bool kvmwall_msr_init(void);
#endif
