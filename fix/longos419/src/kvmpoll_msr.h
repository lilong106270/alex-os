#ifndef LONGOS_KVMPOLL_MSR_H
#define LONGOS_KVMPOLL_MSR_H
#include "types.h"
/* s218 MSR_KVM_POLL_CONTROL claim: MSR 0x4b564d05, gated by KVM CPUID
   signature (leaf 0x40000000) + POLL_CONTROL bit11 of leaf 0x40000001
   EAX. Read-only rdmsr; value is the guest-set poll value (0 or host
   default when never set). */
#define KVMPOLL_MSR_ID 0x4b564d05u
static inline bool kvmpoll_msr_sig_ok(u32 ebx, u32 ecx, u32 edx){
    return ebx == 0x4B4D564Bu && ecx == 0x564B4D56u && edx == 0x0000004Du;
}
static inline bool kvmpoll_msr_gate(u32 feat){ return (feat & (1u << 11)) != 0; }
static inline bool kvmpoll_msr_ok(u32 max_hv, u32 ebx, u32 ecx, u32 edx, u32 feat, u64 v){
    (void)v;
    return max_hv >= 0x40000001u && max_hv < 0x40000100u &&
           kvmpoll_msr_sig_ok(ebx, ecx, edx) && kvmpoll_msr_gate(feat);
}
bool kvmpoll_msr_init(void);
#endif
