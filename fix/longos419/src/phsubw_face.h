#ifndef LONGOS_PHSUBW_FACE_H
#define LONGOS_PHSUBW_FACE_H
#include "types.h"
/* s230 PHSUBW claim: CPUID leaf1 ECX bit9 gate, execute
   PHSUBW known input, verify result. */
static inline bool phsubw_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool phsubw_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && phsubw_face_gate(leaf1_ecx) &&
           lo == 0x002D002300170007ull && hi == 0xFFB7FFC9FFDBFFEDull;
}
bool phsubw_face_init(void);
#endif
