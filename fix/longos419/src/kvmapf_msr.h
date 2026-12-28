#ifndef LONGOS_KVMAPF_MSR_H
#define LONGOS_KVMAPF_MSR_H
#include "types.h"
/* s216 MSR_KVM_ASYNC_PF_EN claim: MSR 0x4b564d02, gated by KVM
   CPUID signature (leaf 0x40000000) + ASYNC_PF bit4 of leaf
   0x40000001 EAX. Read-only rdmsr; value is the guest-set GPA of
   the async page fault structure (0 when never set). */
#define KVMAPF_MSR_ID 0x4b564d02u
static inline bool kvmapf_msr_sig_ok(u32 ebx, u32 ecx, u32 edx){
    return ebx == 0x4B4D564Bu && ecx == 0x564B4D56u && edx == 0x0000004Du;
}
static inline bool kvmapf_msr_gate(u32 feat){ return (feat & (1u << 4)) != 0; }
static inline bool kvmapf_msr_ok(u32 max_hv, u32 ebx, u32 ecx, u32 edx, u32 feat, u64 v){
    (void)v;
    return max_hv >= 0x40000001u && max_hv < 0x40000100u &&
           kvmapf_msr_sig_ok(ebx, ecx, edx) && kvmapf_msr_gate(feat);
}
bool kvmapf_msr_init(void);
#endif
