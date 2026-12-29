#ifndef LONGOS_PSIGNB_FACE_H
#define LONGOS_PSIGNB_FACE_H
#include "types.h"
/* s228 PSIGNB claim: CPUID leaf1 ECX bit9 gate, execute
   PSIGNB known input, verify result. */
static inline bool psignb_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool psignb_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && psignb_face_gate(leaf1_ecx) &&
           lo == 0x080700FBFC000201ull && hi == 0xF0000E0D00F5F600ull;
}
bool psignb_face_init(void);
#endif
