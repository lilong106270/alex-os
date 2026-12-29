#ifndef LONGOS_PHSUBD_FACE_H
#define LONGOS_PHSUBD_FACE_H
#include "types.h"
/* s230 PHSUBD claim: CPUID leaf1 ECX bit9 gate, execute
   PHSUBD known input, verify result. */
static inline bool phsubd_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool phsubd_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && phsubd_face_gate(leaf1_ecx) &&
           lo == 0x000000E600000046ull && hi == 0xFFFFFE8EFFFFFF42ull;
}
bool phsubd_face_init(void);
#endif
