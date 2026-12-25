#ifndef LONGOS_RDSEED_FACE_H
#define LONGOS_RDSEED_FACE_H
#include "types.h"
/* s175 RDSEED claim: CPUID leaf7 sub0 EBX
   bit18 gate + rdseed CF success.
   rng.c uses it internally; claim face
   not covered. Read-only rdseed. */
static inline bool rdseed_face_gate_ok(u32 max_leaf, u32 ebx){
    return max_leaf >= 7u && (ebx & (1u << 18)) != 0;
}
static inline bool rdseed_face_ok(u32 max_leaf, u32 ebx, bool cf){
    return rdseed_face_gate_ok(max_leaf, ebx) && cf;
}
bool rdseed_face_init(void);
#endif
