#ifndef LONGOS_FEAT1D_FACE_H
#define LONGOS_FEAT1D_FACE_H
#include "types.h"
/* s182 leaf1-EDX claim: FPU/TSC/MSR/APIC/SSE/SSE2
   (s181 covered leaf1 ECX). Read-only cpuid. */
static inline bool feat1d_face_fpu(u32 edx){ return (edx & (1u << 0)) != 0; }
static inline bool feat1d_face_tsc(u32 edx){ return (edx & (1u << 4)) != 0; }
static inline bool feat1d_face_msr(u32 edx){ return (edx & (1u << 5)) != 0; }
static inline bool feat1d_face_apic(u32 edx){ return (edx & (1u << 9)) != 0; }
static inline bool feat1d_face_sse(u32 edx){ return (edx & (1u << 25)) != 0; }
static inline bool feat1d_face_sse2(u32 edx){ return (edx & (1u << 26)) != 0; }
static inline u32 feat1d_face_count(u32 edx){
    return (feat1d_face_fpu(edx) ? 1u : 0u) + (feat1d_face_tsc(edx) ? 1u : 0u) +
           (feat1d_face_msr(edx) ? 1u : 0u) + (feat1d_face_apic(edx) ? 1u : 0u) +
           (feat1d_face_sse(edx) ? 1u : 0u) + (feat1d_face_sse2(edx) ? 1u : 0u);
}
static inline bool feat1d_face_ok(u32 max_leaf, u32 edx){
    return max_leaf >= 1u && feat1d_face_count(edx) >= 4u;
}
bool feat1d_face_init(void);
#endif
