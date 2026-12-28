#ifndef LONGOS_BLSMSK_FACE_H
#define LONGOS_BLSMSK_FACE_H
#include "types.h"
/* s224 BLSMSK claim: CPUID leaf7 sub0 EBX bit3 gate, execute
   BLSMSK on known src, verify value. BMI1. */
static inline bool blsmsk_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 3)) != 0; }
static inline bool blsmsk_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && blsmsk_face_gate(leaf7_ebx) && val == 0x000000000000001Full;
}
bool blsmsk_face_init(void);
#endif
