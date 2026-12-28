#ifndef LONGOS_BZHI_FACE_H
#define LONGOS_BZHI_FACE_H
#include "types.h"
/* s222 BZHI claim: CPUID leaf7 sub0 EBX bit8 gate, execute
   BZHI on known src, verify value. BMI2. */
static inline bool bzhi_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 8)) != 0; }
static inline bool bzhi_face_ok(u32 max_leaf, u32 leaf7_ebx, u64 val){
    return max_leaf >= 7u && bzhi_face_gate(leaf7_ebx) && val == 0x00000000000CDEF0ull;
}
bool bzhi_face_init(void);
#endif
