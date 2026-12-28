#ifndef LONGOS_RORX_FACE_H
#define LONGOS_RORX_FACE_H
#include "types.h"
/* s224 RORX claim: CPUID leaf7 sub0 EBX bit8 gate, execute
   RORX on known src, verify value. BMI2. */
static inline bool rorx_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 8)) != 0; }
static inline bool rorx_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && rorx_face_gate(leaf7_ebx) && val == 0xEF0123456789ABCDull;
}
bool rorx_face_init(void);
#endif
