#ifndef LONGOS_SHRX_FACE_H
#define LONGOS_SHRX_FACE_H
#include "types.h"
/* s223 SHRX claim: CPUID leaf7 sub0 EBX bit8 gate, execute
   SHRX on known src, verify value. BMI2. */
static inline bool shrx_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 8)) != 0; }
static inline bool shrx_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && shrx_face_gate(leaf7_ebx) && val == 0x000123456789ABCDull;
}
bool shrx_face_init(void);
#endif
