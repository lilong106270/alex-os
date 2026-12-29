#ifndef LONGOS_PHSUBSW_FACE_H
#define LONGOS_PHSUBSW_FACE_H
#include "types.h"
/* s230 PHSUBSW claim: CPUID leaf1 ECX bit9 gate, execute
   PHSUBSW known input, verify result. */
static inline bool phsubsw_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool phsubsw_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && phsubsw_face_gate(leaf1_ecx) &&
           lo == 0x03E8005080007FFFull && hi == 0xFE70FFC47FFF8000ull;
}
bool phsubsw_face_init(void);
#endif
