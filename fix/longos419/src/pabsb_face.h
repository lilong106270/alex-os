#ifndef LONGOS_PABSB_FACE_H
#define LONGOS_PABSB_FACE_H
#include "types.h"
/* s231 PABSB claim: CPUID leaf1 ECX bit9 gate, execute
   PABSB known input, verify result. */
static inline bool pabsb_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool pabsb_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && pabsb_face_gate(leaf1_ecx) &&
           lo == 0x0807060504030201ull && hi == 0x800F0E0D0C0B0A09ull;
}
bool pabsb_face_init(void);
#endif
