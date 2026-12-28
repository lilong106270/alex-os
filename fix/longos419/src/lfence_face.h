#ifndef LONGOS_LFENCE_FACE_H
#define LONGOS_LFENCE_FACE_H
#include "types.h"
/* s215 LFENCE claim: CPUID leaf1 EDX bit26 (SSE2) gate, execute
   LFENCE. sfence already used by clflush face; lfence was unused. */
static inline bool lfence_face_gate(u32 leaf1_edx){ return (leaf1_edx & (1u << 26)) != 0; }
static inline bool lfence_face_ok(u32 max_leaf, u32 leaf1_edx){
    return max_leaf >= 1u && lfence_face_gate(leaf1_edx);
}
bool lfence_face_init(void);
#endif
