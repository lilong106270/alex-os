#ifndef LONGOS_MSR_FACE_H
#define LONGOS_MSR_FACE_H
#include "types.h"
/* s168 MSR face claim: IA32_EFER
   0xC0000080 (LME bit8, LMA bit10) and
   IA32_APIC_BASE 0x1B (enable bit11,
   base bits12+). s166 read KVM CPUID
   leaves only; MSR face uncovered.
   Gated on CPUID leaf1 EDX bit5 (MSR
   support) so rdmsr never faults on a
   CPU without MSRs. Read-only: never
   writes MSR. Unsupported stays silent. */
#define MSR_FACE_EFER      0xC0000080u
#define MSR_FACE_APIC_BASE 0x1Bu
static inline bool msr_face_supported(u32 leaf1_edx){
    return (leaf1_edx & (1u << 5)) != 0;
}
static inline bool msr_face_efer_ok(u64 efer){
    return (efer & (1ull << 10)) != 0; /* LMA */
}
static inline u64 msr_face_apic_base(u64 v){
    return v & 0xFFFFF000ull;
}
static inline bool msr_face_apic_ok(u64 v){
    return (v & (1ull << 11)) != 0 &&
           msr_face_apic_base(v) != 0;
}
static inline bool msr_face_ok(u32 leaf1_edx, u64 efer, u64 apic){
    return msr_face_supported(leaf1_edx) &&
           msr_face_efer_ok(efer) &&
           msr_face_apic_ok(apic);
}
bool msr_face_init(void);
#endif
