#ifndef LONGOS_MOVBE_FACE_H
#define LONGOS_MOVBE_FACE_H
#include "types.h"
/* s219 MOVBE claim: CPUID leaf1 ECX bit22 gate, execute MOVBE
   big-endian load over known bytes and verify the value. */
static inline bool movbe_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 22)) != 0; }
static inline bool movbe_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 val){
    return max_leaf >= 1u && movbe_face_gate(leaf1_ecx) && val == 0x0123456789ABCDEFull;
}
bool movbe_face_init(void);
#endif
