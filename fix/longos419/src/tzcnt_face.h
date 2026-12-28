#ifndef LONGOS_TZCNT_FACE_H
#define LONGOS_TZCNT_FACE_H
#include "types.h"
/* s219 TZCNT claim: CPUID leaf7 sub0 EBX BMI1 bit3 gate, execute
   TZCNT on a known value and verify the count. */
static inline bool tzcnt_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 3)) != 0; }
static inline bool tzcnt_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 count){
    return max_leaf >= 7u && tzcnt_face_gate(leaf7_ebx) && count == 12u;
}
bool tzcnt_face_init(void);
#endif
