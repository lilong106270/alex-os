#ifndef LONGOS_PDEP_FACE_H
#define LONGOS_PDEP_FACE_H
#include "types.h"
/* s219 PDEP claim: CPUID leaf7 sub0 EBX BMI2 bit8 gate, execute
   PDEP on known src/mask and verify the deposited value. */
static inline bool pdep_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 8)) != 0; }
static inline bool pdep_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && pdep_face_gate(leaf7_ebx) && val == 0x9A00BC00DE00F000ull;
}
bool pdep_face_init(void);
#endif
