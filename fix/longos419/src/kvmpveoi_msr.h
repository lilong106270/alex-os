#ifndef LONGOS_KVMPVEOI_MSR_H
#define LONGOS_KVMPVEOI_MSR_H
#include "types.h"
/* s217 MSR_KVM_PV_EOI_EN claim: MSR 0x4b564d04, gated by KVM CPUID
   signature (leaf 0x40000000) + PV_EOI bit6 of leaf 0x40000001 EAX.
   Read-only rdmsr; value is the guest-set GPA|enable of the PV EOI
   byte (0 when never set). */
#define KVMPVEOI_MSR_ID 0x4b564d04u
static inline bool kvmpveoi_msr_sig_ok(u32 ebx, u32 ecx, u32 edx){
    return ebx == 0x4B4D564Bu && ecx == 0x564B4D56u && edx == 0x0000004Du;
}
static inline bool kvmpveoi_msr_gate(u32 feat){ return (feat & (1u << 6)) != 0; }
static inline bool kvmpveoi_msr_ok(u32 max_hv, u32 ebx, u32 ecx, u32 edx, u32 feat, u64 v){
    (void)v;
    return max_hv >= 0x40000001u && max_hv < 0x40000100u &&
           kvmpveoi_msr_sig_ok(ebx, ecx, edx) && kvmpveoi_msr_gate(feat);
}
bool kvmpveoi_msr_init(void);
#endif
