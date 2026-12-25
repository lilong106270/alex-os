#ifndef LONGOS_FEAT7_FACE_H
#define LONGOS_FEAT7_FACE_H
#include "types.h"
/* s176 CPUID leaf7 feature claim: EBX
   AVX2/BMI2/SMEP/SMAP. Read-only cpuid.
   Replaces monitor-face (KVM masks leaf1
   ECX MONITOR bit in guest, rig diag). */
static inline bool feat7_face_gate_ok(u32 max_leaf){
    return max_leaf >= 7u;
}
static inline bool feat7_face_avx2(u32 ebx){ return (ebx & (1u << 5)) != 0; }
static inline bool feat7_face_bmi2(u32 ebx){ return (ebx & (1u << 8)) != 0; }
static inline bool feat7_face_smep(u32 ebx){ return (ebx & (1u << 7)) != 0; }
static inline bool feat7_face_smap(u32 ebx){ return (ebx & (1u << 20)) != 0; }
static inline bool feat7_face_ok(u32 max_leaf, u32 ebx){
    return feat7_face_gate_ok(max_leaf) &&
           feat7_face_avx2(ebx) && feat7_face_bmi2(ebx);
}
bool feat7_face_init(void);
#endif
