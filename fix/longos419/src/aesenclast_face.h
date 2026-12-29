#ifndef LONGOS_AESENCLAST_FACE_H
#define LONGOS_AESENCLAST_FACE_H
#include "types.h"
/* s226 AESENCLAST claim: CPUID leaf1 ECX bit25 gate, execute
   AESENCLAST known input, verify result. */
static inline bool aesenclast_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 25)) != 0; }
static inline bool aesenclast_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && aesenclast_face_gate(leaf1_ecx) &&
           lo == 0x6363636363636363ull && hi == 0x6363636363636363ull;
}
bool aesenclast_face_init(void);
#endif
