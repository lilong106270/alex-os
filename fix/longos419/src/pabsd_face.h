#ifndef LONGOS_PABSD_FACE_H
#define LONGOS_PABSD_FACE_H
#include "types.h"
/* s231 PABSD claim: CPUID leaf1 ECX bit9 gate, execute
   PABSD known input, verify result. */
static inline bool pabsd_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 9)) != 0; }
static inline bool pabsd_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && pabsd_face_gate(leaf1_ecx) &&
           lo == 0x00030D40000186A0ull && hi == 0x80000000000493E0ull;
}
bool pabsd_face_init(void);
#endif
