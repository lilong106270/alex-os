#ifndef LONGOS_XTOPO_FACE_H
#define LONGOS_XTOPO_FACE_H
#include "types.h"
/* s177 extended-topology claim: CPUID
   leaf 0xB sub0 shift/logical/level type.
   Read-only cpuid. */
static inline u32 xtopo_face_shift(u32 eax){ return eax & 0x1Fu; }
static inline u32 xtopo_face_logical(u32 ebx){ return ebx & 0xFFFFu; }
static inline u32 xtopo_face_level_type(u32 ecx){ return (ecx >> 8) & 0xFFu; }
static inline bool xtopo_face_ok(u32 max_leaf, u32 ebx, u32 ecx){
    return max_leaf >= 0xBu &&
           xtopo_face_logical(ebx) >= 1u &&
           xtopo_face_level_type(ecx) != 0u;
}
bool xtopo_face_init(void);
#endif
