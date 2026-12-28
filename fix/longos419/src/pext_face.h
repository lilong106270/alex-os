#ifndef LONGOS_PEXT_FACE_H
#define LONGOS_PEXT_FACE_H
#include "types.h"
/* s220 PEXT claim: CPUID leaf7 sub0 EBX BMI2 bit8 gate, execute
   PEXT on a known src/mask and verify the extracted value. */
static inline bool pext_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 8)) != 0; }
static inline bool pext_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && pext_face_gate(leaf7_ebx) && val == 0x000000009ABCDEF0ull;
}
bool pext_face_init(void);
#endif
