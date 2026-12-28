#ifndef LONGOS_BLSR_FACE_H
#define LONGOS_BLSR_FACE_H
#include "types.h"
/* s222 BLSR claim: CPUID leaf7 sub0 EBX bit3 gate, execute
   BLSR on known src, verify value. BMI1. */
static inline bool blsr_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 3)) != 0; }
static inline bool blsr_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && blsr_face_gate(leaf7_ebx) && val == 0x123456789ABCDEE0ull;
}
bool blsr_face_init(void);
#endif
