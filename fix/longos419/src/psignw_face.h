#ifndef LONGOS_PSIGNW_FACE_H
#define LONGOS_PSIGNW_FACE_H
#include "types.h"
/* s229 PSIGNW claim: CPUID leaf1 ECX bit9 gate, execute
   PSIGNW known input, verify result. */
static inline bool psignw_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool psignw_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && psignw_face_gate(leaf1_ecx) &&
           lo == 0xFFFC000000020001ull && hi == 0x000800070000FFFBull;
}
bool psignw_face_init(void);
#endif
