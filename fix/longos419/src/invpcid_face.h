#ifndef LONGOS_INVPCID_FACE_H
#define LONGOS_INVPCID_FACE_H
#include "types.h"
/* s213 INVPCID claim: CPUID leaf7 sub0 EBX bit10 gate, execute
   INVPCID type 2 (all contexts incl. global, zero descriptor). */
static inline bool invpcid_face_gate(u32 leaf7_ebx){ return (leaf7_ebx & (1u << 10)) != 0; }
static inline bool invpcid_face_ok(u32 max_leaf, u32 leaf7_ebx){
    return max_leaf >= 7u && invpcid_face_gate(leaf7_ebx);
}
bool invpcid_face_init(void);
#endif
