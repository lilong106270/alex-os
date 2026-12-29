#ifndef LONGOS_PMULHRSW_FACE_H
#define LONGOS_PMULHRSW_FACE_H
#include "types.h"
/* s228 PMULHRSW claim: CPUID leaf1 ECX bit9 gate, execute
   PMULHRSW known input, verify result. */
static inline bool pmulhrsw_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool pmulhrsw_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && pmulhrsw_face_gate(leaf1_ecx) &&
           lo == 0x7FFEE00010002000ull && hi == 0xE0000000FFE1001Full;
}
bool pmulhrsw_face_init(void);
#endif
