/* kvm_cpuid.c - s166 KVM CPUID claim.
   Silent when the hypervisor signature is
   not KVM; KVM present but implausible
   max leaf / features is loud. */
#include "kvm_cpuid.h"
#ifndef LONGOS_KVM_CPUID_HOST_TEST
#include "serial.h"

static void cpuid_leaf(u32 leaf, u32 *a, u32 *b,
                       u32 *c, u32 *d){
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(0u));
}

bool kvm_cpuid_init(void){
    u32 max_leaf, ebx, ecx, edx;
    cpuid_leaf(KVM_CPUID_LEAF_SIG, &max_leaf, &ebx, &ecx, &edx);
    if(!kvm_cpuid_sig_ok(ebx, ecx, edx))
        return false;   /* absent: silent */
    u32 feat, b2, c2, d2;
    cpuid_leaf(KVM_CPUID_LEAF_FEAT, &feat, &b2, &c2, &d2);
    serial_text("[KVM-CPUID] max=");
    serial_hex32(max_leaf);
    serial_text(" feat=");
    serial_hex32(feat);
    serial_text(kvm_cpuid_face_ok(max_leaf, ebx, ecx, edx,
                                  feat) ?
        " PASS (unverified on real hw)\r\n" :
        " FAIL\r\n");
    return kvm_cpuid_face_ok(max_leaf, ebx, ecx, edx, feat);
}
#endif
