#ifndef LONGOS_ANDN_FACE_H
#define LONGOS_ANDN_FACE_H
#include "types.h"
/* s221 ANDN claim: CPUID leaf7 sub0 EBX BMI1 bit3 gate, execute
   ANDN on known a/b, verify ~a&b value. */
static inline bool andn_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 3)) != 0; }
static inline bool andn_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && andn_face_gate(leaf7_ebx) && val == 0x0034007800BC00F0ull;
}
bool andn_face_init(void);
#endif
