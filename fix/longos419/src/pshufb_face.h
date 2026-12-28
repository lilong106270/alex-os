#ifndef LONGOS_PSHUFB_FACE_H
#define LONGOS_PSHUFB_FACE_H
#include "types.h"
/* s225 PSHUFB claim: CPUID leaf1 ECX bit9 gate, execute
   PSHUFB known input, verify result. */
static inline bool pshufb_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool pshufb_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && pshufb_face_gate(leaf1_ecx) &&
           lo == 0x08090A0B0C0D0E0Full && hi == 0x0001020304050607ull;
}
bool pshufb_face_init(void);
#endif
