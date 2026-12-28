#ifndef LONGOS_CACHE4_FACE_H
#define LONGOS_CACHE4_FACE_H
#include "types.h"
/* s212 deterministic-cache terminator claim: CPUID leaf4 sub4 type
   (sub0 data, sub1 instruction, sub2 L2, sub3 L3 covered earlier).
   Read-only cpuid. */
static inline u32 cache4_face_type(u32 eax){ return eax & 0x1Fu; }
static inline u32 cache4_face_level(u32 eax){ return (eax >> 5) & 0x7u; }
static inline bool cache4_face_ok(u32 max_leaf, u32 eax){
    return max_leaf >= 4u && cache4_face_type(eax) == 0u;
}
bool cache4_face_init(void);
#endif
