#ifndef LONGOS_CACHE_FACE_H
#define LONGOS_CACHE_FACE_H
#include "types.h"
/* s175 cache-geometry claim: CPUID leaves
   0x80000005 (L1D/L1I KB) and 0x80000006
   (L2 KB). Read-only cpuid. */
static inline u32 cache_face_l1d_kb(u32 ecx){ return (ecx >> 24) & 0xFFu; }
static inline u32 cache_face_l1i_kb(u32 edx){ return (edx >> 24) & 0xFFu; }
static inline u32 cache_face_l2_kb(u32 ecx){ return (ecx >> 16) & 0xFFFFu; }
static inline bool cache_face_ok(u32 max_ext, u32 l1_ecx, u32 l1_edx, u32 l2_ecx){
    return max_ext >= 0x80000006u &&
           cache_face_l1d_kb(l1_ecx) > 0 &&
           cache_face_l1i_kb(l1_edx) > 0 &&
           cache_face_l2_kb(l2_ecx) > 0;
}
bool cache_face_init(void);
#endif
