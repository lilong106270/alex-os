#ifndef LONGOS_RDRAND_FACE_H
#define LONGOS_RDRAND_FACE_H
#include "types.h"
/* s174 RDRAND claim: CPUID leaf1 ECX
   bit30 gate + rdrand CF success.
   rng.c uses it internally; claim face
   not covered. Read-only rdrand. */
static inline bool rdrand_face_gate_ok(u32 ecx){
    return (ecx & (1u << 30)) != 0;
}
static inline bool rdrand_face_ok(u32 ecx, bool cf){
    return rdrand_face_gate_ok(ecx) && cf;
}
bool rdrand_face_init(void);
#endif
