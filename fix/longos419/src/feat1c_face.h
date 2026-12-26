#ifndef LONGOS_FEAT1C_FACE_H
#define LONGOS_FEAT1C_FACE_H
#include "types.h"
/* s181 leaf1-ECX claim: CPUID leaf1 ECX feature bits
   (cpuid-face covered max/vendor/family/model only).
   Read-only cpuid. */
static inline bool feat1c_face_sse3(u32 ecx){ return (ecx & (1u << 0)) != 0; }
static inline bool feat1c_face_ssse3(u32 ecx){ return (ecx & (1u << 9)) != 0; }
static inline bool feat1c_face_sse41(u32 ecx){ return (ecx & (1u << 19)) != 0; }
static inline bool feat1c_face_sse42(u32 ecx){ return (ecx & (1u << 20)) != 0; }
static inline bool feat1c_face_popcnt(u32 ecx){ return (ecx & (1u << 23)) != 0; }
static inline u32 feat1c_face_count(u32 ecx){
    return (feat1c_face_sse3(ecx) ? 1u : 0u) +
           (feat1c_face_ssse3(ecx) ? 1u : 0u) +
           (feat1c_face_sse41(ecx) ? 1u : 0u) +
           (feat1c_face_sse42(ecx) ? 1u : 0u) +
           (feat1c_face_popcnt(ecx) ? 1u : 0u);
}
static inline bool feat1c_face_ok(u32 max_leaf, u32 ecx){
    return max_leaf >= 1u && feat1c_face_count(ecx) >= 3u;
}
bool feat1c_face_init(void);
#endif
