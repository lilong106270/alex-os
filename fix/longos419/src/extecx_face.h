#ifndef LONGOS_EXTECX_FACE_H
#define LONGOS_EXTECX_FACE_H
#include "types.h"
/* s180 extended-ECX claim: CPUID leaf 0x80000001 ECX
   LAHF/LZCNT/PREFETCHW (s176 covered same-leaf EDX).
   Read-only cpuid. */
static inline bool extecx_face_lahf(u32 ecx){ return (ecx & (1u << 0)) != 0; }
static inline bool extecx_face_lzcnt(u32 ecx){ return (ecx & (1u << 5)) != 0; }
static inline bool extecx_face_prefetchw(u32 ecx){ return (ecx & (1u << 8)) != 0; }
static inline bool extecx_face_ok(u32 max_ext, u32 ecx){
    return max_ext >= 0x80000001u && ecx != 0u &&
           (extecx_face_lahf(ecx) || extecx_face_lzcnt(ecx));
}
bool extecx_face_init(void);
#endif
