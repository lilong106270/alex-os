#ifndef LONGOS_SARX_FACE_H
#define LONGOS_SARX_FACE_H
#include "types.h"
/* s223 SARX claim: CPUID leaf7 sub0 EBX bit8 gate, execute
   SARX on known src, verify value. BMI2. */
static inline bool sarx_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 8)) != 0; }
static inline bool sarx_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && sarx_face_gate(leaf7_ebx) && val == 0xFFFF23456789ABCDull;
}
bool sarx_face_init(void);
#endif
