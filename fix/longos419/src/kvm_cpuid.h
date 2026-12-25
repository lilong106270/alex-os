#ifndef LONGOS_KVM_CPUID_H
#define LONGOS_KVM_CPUID_H
#include "types.h"

/* s166 KVM hypervisor CPUID claim: leaf
   0x40000000 max leaf + signature in
   EBX/ECX/EDX ("KVMKVMKVM"), leaf
   0x40000001 feature bits in EAX. Resident
   under KVM; cpuinfo reads only standard
   and extended leaves, so this claim is
   read-only CPUID, never writes MSRs.
   Signature mismatch (real hw / other
   hypervisor) stays silent. Clean
   implementation from the KVM CPUID
   layout. */
#define KVM_CPUID_LEAF_SIG  0x40000000u
#define KVM_CPUID_LEAF_FEAT 0x40000001u
static inline bool kvm_cpuid_sig_ok(u32 ebx, u32 ecx,
                                    u32 edx){
    return ebx == 0x4B4D564Bu &&   /* "KVMK" */
           ecx == 0x564B4D56u &&   /* "VMKV" */
           edx == 0x0000004Du;     /* "M\0\0\0" */
}
static inline bool kvm_cpuid_max_ok(u32 eax){
    return eax >= KVM_CPUID_LEAF_FEAT &&
           eax < KVM_CPUID_LEAF_SIG + 0x100u;
}
static inline bool kvm_cpuid_feat_ok(u32 feat){
    return feat != 0 && feat != 0xFFFFFFFFu;
}
static inline bool kvm_cpuid_face_ok(u32 max_leaf, u32 ebx,
                                     u32 ecx, u32 edx,
                                     u32 feat){
    return kvm_cpuid_max_ok(max_leaf) &&
           kvm_cpuid_sig_ok(ebx, ecx, edx) &&
           kvm_cpuid_feat_ok(feat);
}
bool kvm_cpuid_init(void);
#endif
