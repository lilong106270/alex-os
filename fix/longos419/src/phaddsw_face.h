#ifndef LONGOS_PHADDSW_FACE_H
#define LONGOS_PHADDSW_FACE_H
#include "types.h"
/* s228 PHADDSW claim: CPUID leaf1 ECX bit9 gate, execute
   PHADDSW known input, verify result. */
static inline bool phaddsw_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool phaddsw_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && phaddsw_face_gate(leaf1_ecx) &&
           lo == 0x0000000380007FFFull && hi == 0x80007FFF0046001Eull;
}
bool phaddsw_face_init(void);
#endif
