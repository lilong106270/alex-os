#ifndef LONGOS_PMADDUBSW_FACE_H
#define LONGOS_PMADDUBSW_FACE_H
#include "types.h"
/* s229 PMADDUBSW claim: CPUID leaf1 ECX bit9 gate, execute
   PMADDUBSW known input, verify result. */
static inline bool pmaddubsw_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool pmaddubsw_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && pmaddubsw_face_gate(leaf1_ecx) &&
           lo == 0xFF6AFF92FFBAFFE2ull && hi == 0xFECAFEF2FF1AFF42ull;
}
bool pmaddubsw_face_init(void);
#endif
