#ifndef LONGOS_FPU_FACE_H
#define LONGOS_FPU_FACE_H
#include "types.h"
/* s173 FPU/SSE claim: CPUID leaf1 EDX
   FPU bit0 + FXSR bit24 + SSE bit25,
   x87 control/status word, MXCSR.
   s172 covered XSAVE/XCR0 only.
   Read-only fnstcw/fnstsw/stmxcsr. */
static inline bool fpu_face_gate_ok(u32 leaf1_edx){
    return (leaf1_edx & (1u << 0)) != 0 &&
           (leaf1_edx & (1u << 24)) != 0 &&
           (leaf1_edx & (1u << 25)) != 0;
}
static inline bool fpu_face_values_ok(u32 cw, u32 sw, u32 mxcsr){
    return (cw & 0x003Fu) == 0x003Fu &&
           sw != 0xFFFFu &&
           (mxcsr & 0x1F80u) == 0x1F80u;
}
static inline bool fpu_face_ok(u32 leaf1_edx, u32 cw, u32 sw, u32 mxcsr){
    return fpu_face_gate_ok(leaf1_edx) &&
           fpu_face_values_ok(cw, sw, mxcsr);
}
bool fpu_face_init(void);
#endif
