#ifndef LONGOS_PERFMON_FACE_H
#define LONGOS_PERFMON_FACE_H
#include "types.h"
/* s178 arch-perfmon claim: CPUID leaf 0xA
   EAX version/counters/width, EDX fixed
   counters. Read-only cpuid, no PMC MSR. */
static inline u32 perfmon_face_version(u32 eax){ return eax & 0xFFu; }
static inline u32 perfmon_face_counters(u32 eax){ return (eax >> 8) & 0xFFu; }
static inline u32 perfmon_face_width(u32 eax){ return (eax >> 16) & 0xFFu; }
static inline u32 perfmon_face_fixed(u32 edx){ return edx & 0x1Fu; }
static inline bool perfmon_face_ok(u32 max_leaf, u32 eax){
    return max_leaf >= 0xAu &&
           perfmon_face_version(eax) >= 1u &&
           perfmon_face_counters(eax) >= 1u;
}
bool perfmon_face_init(void);
#endif
