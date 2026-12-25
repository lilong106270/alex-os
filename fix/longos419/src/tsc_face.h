#ifndef LONGOS_TSC_FACE_H
#define LONGOS_TSC_FACE_H
#include "types.h"
/* s170 TSC claim: CPUID leaf1 EDX TSC
   bit4 gate, leaf 0x80000007 EDX
   invariant-TSC bit8 printed, rdtsc
   two reads advance. sched uses rdtsc
   internally; claim face uncovered.
   Read-only: never writes MSR.
   Unsupported stays silent. */
static inline bool tsc_face_supported(u32 leaf1_edx){
    return (leaf1_edx & (1u << 4)) != 0;
}
static inline bool tsc_face_invariant(u32 leaf7_edx){
    return (leaf7_edx & (1u << 8)) != 0;
}
static inline bool tsc_face_advances(u64 t1, u64 t2){
    return t2 > t1;
}
static inline bool tsc_face_ok(u32 leaf1_edx, u64 t1, u64 t2){
    return tsc_face_supported(leaf1_edx) &&
           tsc_face_advances(t1, t2);
}
bool tsc_face_init(void);
#endif
