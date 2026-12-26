#ifndef LONGOS_L2CACHE_FACE_H
#define LONGOS_L2CACHE_FACE_H
#include "types.h"
/* s181 L2 cache claim: CPUID leaf4 sub2 type/level/line
   (s177 sub0 data, s180 sub1 instruction). Read-only cpuid. */
static inline u32 l2cache_face_type(u32 eax){ return eax & 0x1Fu; }
static inline u32 l2cache_face_level(u32 eax){ return (eax >> 5) & 0x7u; }
static inline u32 l2cache_face_line(u32 ebx){ return (ebx & 0xFFFu) + 1u; }
static inline u32 l2cache_face_ways(u32 ebx){ return ((ebx >> 22) & 0x3FFu) + 1u; }
static inline u32 l2cache_face_sets(u32 ecx){ return ecx + 1u; }
static inline bool l2cache_face_ok(u32 max_leaf, u32 eax, u32 ebx){
    return max_leaf >= 4u &&
           l2cache_face_type(eax) == 3u &&
           l2cache_face_level(eax) == 2u &&
           l2cache_face_line(ebx) >= 16u;
}
bool l2cache_face_init(void);
#endif
