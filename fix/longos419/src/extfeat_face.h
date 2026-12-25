#ifndef LONGOS_EXTFEAT_FACE_H
#define LONGOS_EXTFEAT_FACE_H
#include "types.h"
/* s176 extended-feature claim: CPUID leaf
   0x80000001 EDX NX/LM/RDTSCP.
   Read-only cpuid. */
static inline bool extfeat_face_nx(u32 edx){ return (edx & (1u << 20)) != 0; }
static inline bool extfeat_face_lm(u32 edx){ return (edx & (1u << 29)) != 0; }
static inline bool extfeat_face_rdtscp(u32 edx){ return (edx & (1u << 27)) != 0; }
static inline bool extfeat_face_ok(u32 max_ext, u32 edx){
    return max_ext >= 0x80000001u &&
           extfeat_face_nx(edx) && extfeat_face_lm(edx);
}
bool extfeat_face_init(void);
#endif
