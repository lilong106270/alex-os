#ifndef LONGOS_ICACHE_FACE_H
#define LONGOS_ICACHE_FACE_H
#include "types.h"
/* s180 instruction-cache claim: CPUID leaf4 sub1
   type/level/line/ways/sets (s177 covered sub0 data).
   Read-only cpuid. */
static inline u32 icache_face_type(u32 eax){ return eax & 0x1Fu; }
static inline u32 icache_face_level(u32 eax){ return (eax >> 5) & 0x7u; }
static inline u32 icache_face_line(u32 ebx){ return (ebx & 0xFFFu) + 1u; }
static inline u32 icache_face_ways(u32 ebx){ return ((ebx >> 22) & 0x3FFu) + 1u; }
static inline u32 icache_face_sets(u32 ecx){ return ecx + 1u; }
static inline bool icache_face_ok(u32 max_leaf, u32 eax, u32 ebx){
    return max_leaf >= 4u &&
           icache_face_type(eax) == 2u &&
           icache_face_level(eax) >= 1u &&
           icache_face_line(ebx) >= 16u;
}
bool icache_face_init(void);
#endif
