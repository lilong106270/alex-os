#ifndef LONGOS_CLFLUSHOPT_FACE_H
#define LONGOS_CLFLUSHOPT_FACE_H
#include "types.h"
/* s213 CLFLUSHOPT claim: CPUID leaf7 sub0 EBX bit23 gate, execute
   CLFLUSHOPT on an own static cache line followed by SFENCE. */
static inline bool clflushopt_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 23)) != 0; }
static inline bool clflushopt_face_ok(u32 max_leaf, u32 leaf7_ebx){
    return max_leaf >= 7u && clflushopt_face_gate(leaf7_ebx);
}
bool clflushopt_face_init(void);
#endif
