#ifndef LONGOS_PSIGND_FACE_H
#define LONGOS_PSIGND_FACE_H
#include "types.h"
/* s229 PSIGND claim: CPUID leaf1 ECX bit9 gate, execute
   PSIGND known input, verify result. */
static inline bool psignd_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool psignd_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && psignd_face_gate(leaf1_ecx) &&
           lo == 0x00000000FFFFFF9Cull && hi == 0x000001900000012Cull;
}
bool psignd_face_init(void);
#endif
