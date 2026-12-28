#ifndef LONGOS_BLSI_FACE_H
#define LONGOS_BLSI_FACE_H
#include "types.h"
/* s222 BLSI claim: CPUID leaf7 sub0 EBX bit3 gate, execute
   BLSI on known src, verify value. BMI1. */
static inline bool blsi_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 3)) != 0; }
static inline bool blsi_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && blsi_face_gate(leaf7_ebx) && val == 0x0000000000000010ull;
}
bool blsi_face_init(void);
#endif
