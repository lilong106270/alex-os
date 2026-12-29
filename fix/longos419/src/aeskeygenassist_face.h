#ifndef LONGOS_AESKEYGENASSIST_FACE_H
#define LONGOS_AESKEYGENASSIST_FACE_H
#include "types.h"
/* s227 AESKEYGENASSIST claim: CPUID leaf1 ECX bit25 gate, execute
   AESKEYGENASSIST known input, verify result. */
static inline bool aeskeygenassist_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 25)) != 0; }
static inline bool aeskeygenassist_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 lo, u64 hi){
    return max_leaf >= 1u && aeskeygenassist_face_gate(leaf1_ecx) &&
           lo == 0x6363636363636363ull && hi == 0x6363636363636363ull;
}
bool aeskeygenassist_face_init(void);
#endif
