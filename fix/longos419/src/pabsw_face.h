#ifndef LONGOS_PABSW_FACE_H
#define LONGOS_PABSW_FACE_H
#include "types.h"
/* s231 PABSW claim: CPUID leaf1 ECX bit9 gate, execute
   PABSW known input, verify result. */
static inline bool pabsw_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool pabsw_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && pabsw_face_gate(leaf1_ecx) &&
           lo == 0x0190012C00C80064ull && hi == 0x800002BC025801F4ull;
}
bool pabsw_face_init(void);
#endif
