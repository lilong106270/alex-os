#ifndef LONGOS_ADCX_FACE_H
#define LONGOS_ADCX_FACE_H
#include "types.h"
/* s220 ADCX claim: CPUID leaf7 sub0 EBX ADX bit19 gate, execute
   ADCX with CF clear on all-ones plus one, verify val/carry. */
static inline bool adcx_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 19)) != 0; }
static inline bool adcx_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val, u64 carry){
    return max_leaf >= 7u && adcx_face_gate(leaf7_ebx) && val == 0u && carry == 1u;
}
bool adcx_face_init(void);
#endif
