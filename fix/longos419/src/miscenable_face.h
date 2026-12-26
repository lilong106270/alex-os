#ifndef LONGOS_MISCENABLE_FACE_H
#define LONGOS_MISCENABLE_FACE_H
#include "types.h"
/* s179 IA32_MISC_ENABLE claim: MSR 0x1A0,
   gated by CPUID leaf1 EDX MSR bit5.
   Read-only rdmsr, never writes MSR. */
#define MISCENABLE_FACE_MSR 0x1A0u
static inline bool miscenable_face_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 5)) != 0; }
static inline bool miscenable_face_ok(u32 leaf1_edx, u64 v){
    return miscenable_face_gate(leaf1_edx) && v != 0u;
}
bool miscenable_face_init(void);
#endif
