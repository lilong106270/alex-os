#ifndef LONGOS_MTRR_PAT_H
#define LONGOS_MTRR_PAT_H
#include "types.h"
/* s169 MTRR/PAT MSR claim: IA32_MTRRCAP
   0xFE (VCNT bits0-7) and IA32_PAT 0x277
   (8 memory-type bytes). s168 read EFER/
   APIC_BASE only; MTRR/PAT face uncovered.
   Gated on CPUID leaf1 EDX MSR(bit5)+
   MTRR(bit12)+PAT(bit16) so rdmsr never
   faults on a CPU without them. Read-only:
   never writes MSR. Unsupported silent. */
#define MTRR_PAT_MTRRCAP 0xFEu
#define MTRR_PAT_PAT     0x277u
static inline bool mtrr_pat_supported(u32 leaf1_edx){
    return (leaf1_edx & (1u << 5)) != 0 &&
           (leaf1_edx & (1u << 12)) != 0 &&
           (leaf1_edx & (1u << 16)) != 0;
}
static inline u32 mtrr_pat_vcnt(u64 mtrrcap){
    return (u32)(mtrrcap & 0xFFu);
}
static inline bool mtrr_pat_type_ok(u32 t){
    return t == 0 || t == 1 || t == 4 ||
           t == 5 || t == 6 || t == 7;
}
static inline bool mtrr_pat_pat_ok(u64 pat){
    return pat != 0 && mtrr_pat_type_ok((u32)(pat & 0xFFu));
}
static inline bool mtrr_pat_face_ok(u32 leaf1_edx, u64 mtrrcap, u64 pat){
    return mtrr_pat_supported(leaf1_edx) &&
           mtrr_pat_vcnt(mtrrcap) > 0 &&
           mtrr_pat_pat_ok(pat);
}
bool mtrr_pat_init(void);
#endif
