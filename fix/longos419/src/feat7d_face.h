#ifndef LONGOS_FEAT7D_FACE_H
#define LONGOS_FEAT7D_FACE_H
#include "types.h"
/* s179 leaf7-EDX claim: CPUID leaf7 sub0 EDX
   (s176 covered EBX/ECX only). Read-only cpuid. */
static inline bool feat7d_face_spec_ctrl(u32 edx){ return (edx & (1u << 26)) != 0; }
static inline bool feat7d_face_arch_cap(u32 edx){ return (edx & (1u << 29)) != 0; }
static inline bool feat7d_face_ok(u32 max_leaf, u32 edx){
    return max_leaf >= 7u && edx != 0u &&
           (feat7d_face_spec_ctrl(edx) || feat7d_face_arch_cap(edx));
}
bool feat7d_face_init(void);
#endif
