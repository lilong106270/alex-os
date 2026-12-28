#ifndef LONGOS_CLFLUSH_FACE_H
#define LONGOS_CLFLUSH_FACE_H
#include "types.h"
/* s214 CLFLUSH claim: CPUID leaf1 EDX bit19 (CLFSH) gate, execute
   CLFLUSH on an owned static cache line + SFENCE. */
static inline bool clflush_face_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 19)) != 0; }
static inline bool clflush_face_ok(u32 max_leaf, u32 leaf1_edx){
    return max_leaf >= 1u && clflush_face_gate(leaf1_edx);
}
bool clflush_face_init(void);
#endif
