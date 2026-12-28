#ifndef LONGOS_MULX_FACE_H
#define LONGOS_MULX_FACE_H
#include "types.h"
/* s221 MULX claim: CPUID leaf7 sub0 EBX BMI2 bit8 gate, execute
   MULX with RDX all-ones times two, verify hi/lo. */
static inline bool mulx_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 8)) != 0; }
static inline bool mulx_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 hi, u64 lo){
    return max_leaf >= 7u && mulx_face_gate(leaf7_ebx) && hi == 1u && lo == 0xFFFFFFFFFFFFFFFEull;
}
bool mulx_face_init(void);
#endif
