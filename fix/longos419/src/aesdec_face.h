#ifndef LONGOS_AESDEC_FACE_H
#define LONGOS_AESDEC_FACE_H
#include "types.h"
/* s225 AESDEC claim: CPUID leaf1 ECX bit25 gate, execute
   AESDEC known input, verify result. */
static inline bool aesdec_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 25)) != 0; }
static inline bool aesdec_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && aesdec_face_gate(leaf1_ecx) &&
           lo == 0x5252525252525252ull && hi == 0x5252525252525252ull;
}
bool aesdec_face_init(void);
#endif
