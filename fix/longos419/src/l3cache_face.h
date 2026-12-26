#ifndef LONGOS_L3CACHE_FACE_H
#define LONGOS_L3CACHE_FACE_H
#include "types.h"
/* s182 L3 cache claim: CPUID leaf4 sub3 type/level/line
   (s177 sub0 data, s180 sub1 instruction, s181 sub2 L2).
   Read-only cpuid. */
static inline u32 l3cache_face_type(u32 eax){ return eax & 0x1Fu; }
static inline u32 l3cache_face_level(u32 eax){ return (eax >> 5) & 0x7u; }
static inline u32 l3cache_face_line(u32 ebx){ return (ebx & 0xFFFu) + 1u; }
static inline u32 l3cache_face_ways(u32 ebx){ return ((ebx >> 22) & 0x3FFu) + 1u; }
static inline u32 l3cache_face_sets(u32 ecx){ return ecx + 1u; }
static inline bool l3cache_face_ok(u32 max_leaf, u32 eax, u32 ebx){
    return max_leaf >= 4u &&
           l3cache_face_type(eax) == 3u &&
           l3cache_face_level(eax) == 3u &&
           l3cache_face_line(ebx) >= 16u;
}
bool l3cache_face_init(void);
#endif
