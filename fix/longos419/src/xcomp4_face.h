#ifndef LONGOS_XCOMP4_FACE_H
#define LONGOS_XCOMP4_FACE_H
#include "types.h"
/* s211 xsave component face (leaf0D sub4 BNDCSR state): gated by leaf1 ECX XSAVE bit26 + leaf0D sub0 EAX valid bit4.
   CPUID read only. */
static inline bool xcomp4_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 26)) != 0; }
static inline bool xcomp4_face_valid(u32 sub0_eax){ return (sub0_eax & (1u << 4)) != 0; }
static inline bool xcomp4_face_ok(u32 max_leaf, u32 leaf1_ecx, u32 sub0_eax, u32 size, u32 offset){
    return max_leaf >= 0xDu && xcomp4_face_gate(leaf1_ecx) && xcomp4_face_valid(sub0_eax) &&
           size >= 64u && offset >= 512u;
}
bool xcomp4_face_init(void);
#endif
