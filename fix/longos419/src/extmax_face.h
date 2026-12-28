#ifndef LONGOS_EXTMAX_FACE_H
#define LONGOS_EXTMAX_FACE_H
#include "types.h"
/* s212 extended-max-leaf claim: CPUID leaf 0x80000000 EAX max extended leaf.
   Read-only cpuid. */
static inline bool extmax_face_ok(u32 max_ext){
    return max_ext >= 0x80000008u && max_ext <= 0x800000FFu;
}
bool extmax_face_init(void);
#endif
