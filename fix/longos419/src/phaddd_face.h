#ifndef LONGOS_PHADDD_FACE_H
#define LONGOS_PHADDD_FACE_H
#include "types.h"
/* s227 PHADDD claim: CPUID leaf1 ECX bit9 gate, execute
   PHADDD known input, verify result. */
static inline bool phaddd_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool phaddd_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && phaddd_face_gate(leaf1_ecx) &&
           lo == 0x0000000700000003ull && hi == 0x000000460000001Eull;
}
bool phaddd_face_init(void);
#endif
