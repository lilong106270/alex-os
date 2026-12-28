#ifndef LONGOS_KVMSTEAL_MSR_H
#define LONGOS_KVMSTEAL_MSR_H
#include "types.h"
/* s217 MSR_KVM_STEAL_TIME claim: MSR 0x4b564d03, gated by KVM CPUID
   signature (leaf 0x40000000) + STEAL_TIME bit5 of leaf 0x40000001
   EAX. Read-only rdmsr; value is the guest-set GPA|enable of the
   steal-time structure (0 when never set). */
#define KVMSTEAL_MSR_ID 0x4b564d03u
static inline bool kvmsteal_msr_sig_ok(u32 ebx, u32 ecx, u32 edx){
    return ebx == 0x4B4D564Bu && ecx == 0x564B4D56u && edx == 0x0000004Du;
}
static inline bool kvmsteal_msr_gate(u32 feat){ return (feat & (1u << 5)) != 0; }
static inline bool kvmsteal_msr_ok(u32 max_hv, u32 ebx, u32 ecx, u32 edx, u32 feat, u64 v){
    (void)v;
    return max_hv >= 0x40000001u && max_hv < 0x40000100u &&
           kvmsteal_msr_sig_ok(ebx, ecx, edx) && kvmsteal_msr_gate(feat);
}
bool kvmsteal_msr_init(void);
#endif
