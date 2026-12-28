#ifndef LONGOS_PCLMULQDQ_FACE_H
#define LONGOS_PCLMULQDQ_FACE_H
#include "types.h"
/* s225 PCLMULQDQ claim: CPUID leaf1 ECX bit1 gate, execute
   PCLMULQDQ known input, verify result. */
static inline bool pclmulqdq_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 1)) != 0; }
static inline bool pclmulqdq_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && pclmulqdq_face_gate(leaf1_ecx) &&
           lo == 0x0000000000000006ull && hi == 0x0000000000000000ull;
}
bool pclmulqdq_face_init(void);
#endif
