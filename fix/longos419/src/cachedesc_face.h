#ifndef LONGOS_CACHEDESC_FACE_H
#define LONGOS_CACHEDESC_FACE_H
#include "types.h"
/* s178 cache-descriptor claim: CPUID leaf2
   EAX[7:0] iterations + descriptor bytes in
   EAX[31:8]/EBX/ECX/EDX. Read-only cpuid. */
static inline u32 cachedesc_face_iters(u32 eax){ return eax & 0xFFu; }
static inline bool cachedesc_face_has_desc(u32 eax, u32 ebx, u32 ecx, u32 edx){
    return (eax & 0xFFFFFF00u) != 0 || ebx != 0 || ecx != 0 || edx != 0;
}
static inline bool cachedesc_face_ok(u32 max_leaf, u32 eax, u32 ebx, u32 ecx, u32 edx){
    return max_leaf >= 2u && cachedesc_face_iters(eax) >= 1u &&
           cachedesc_face_has_desc(eax, ebx, ecx, edx);
}
bool cachedesc_face_init(void);
#endif
