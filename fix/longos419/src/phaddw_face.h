#ifndef LONGOS_PHADDW_FACE_H
#define LONGOS_PHADDW_FACE_H
#include "types.h"
/* s227 PHADDW claim: CPUID leaf1 ECX bit9 gate, execute
   PHADDW known input, verify result. */
static inline bool phaddw_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool phaddw_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && phaddw_face_gate(leaf1_ecx) &&
           lo == 0x000F000B00070003ull && hi == 0x0096006E0046001Eull;
}
bool phaddw_face_init(void);
#endif
