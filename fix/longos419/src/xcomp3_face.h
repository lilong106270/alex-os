#ifndef LONGOS_XCOMP3_FACE_H
#define LONGOS_XCOMP3_FACE_H
#include "types.h"
/* s211 xsave component face (leaf0D sub3 BNDREGS state): gated by leaf1 ECX XSAVE bit26 + leaf0D sub0 EAX valid bit3.
   CPUID read only. */
static inline bool xcomp3_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 26)) != 0; }
static inline bool xcomp3_face_valid(u32 sub0_eax){ return (sub0_eax & (1u << 3)) != 0; }
static inline bool xcomp3_face_ok(u32 max_leaf, u32 leaf1_ecx, u32 sub0_eax, u32 size, u32 offset){
    return max_leaf >= 0xDu && xcomp3_face_gate(leaf1_ecx) && xcomp3_face_valid(sub0_eax) &&
           size >= 64u && offset >= 512u;
}
bool xcomp3_face_init(void);
#endif
