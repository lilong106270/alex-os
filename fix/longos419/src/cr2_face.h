#ifndef LONGOS_CR2_FACE_H
#define LONGOS_CR2_FACE_H
#include "types.h"
/* s216 CR2 claim: page-fault linear address register read face.
   cr_face reads CR0/CR4, cr3/cr8 faces read CR3/CR8; CR2 had no
   claim face (lx entry uses it as scratch, not a claim). */
static inline bool cr2_face_gate(u32 max_leaf){ return max_leaf >= 1u; }
static inline bool cr2_face_ok(u32 max_leaf, u64 cr2){
    (void)cr2;
    return cr2_face_gate(max_leaf);
}
bool cr2_face_init(void);
#endif
