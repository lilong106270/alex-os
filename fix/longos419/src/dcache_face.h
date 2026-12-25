#ifndef LONGOS_DCACHE_FACE_H
#define LONGOS_DCACHE_FACE_H
#include "types.h"
/* s177 deterministic-cache claim: CPUID
   leaf4 sub0 type/level/line/ways/sets.
   Read-only cpuid. */
static inline u32 dcache_face_type(u32 eax){ return eax & 0x1Fu; }
static inline u32 dcache_face_level(u32 eax){ return (eax >> 5) & 0x7u; }
static inline u32 dcache_face_line(u32 ebx){ return (ebx & 0xFFFu) + 1u; }
static inline u32 dcache_face_ways(u32 ebx){ return ((ebx >> 22) & 0x3FFu) + 1u; }
static inline bool dcache_face_ok(u32 max_leaf, u32 eax, u32 ebx){
    return max_leaf >= 4u &&
           dcache_face_type(eax) == 1u &&
           dcache_face_level(eax) >= 1u &&
           dcache_face_line(ebx) >= 16u;
}
bool dcache_face_init(void);
#endif
