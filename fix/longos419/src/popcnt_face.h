#ifndef LONGOS_POPCNT_FACE_H
#define LONGOS_POPCNT_FACE_H
#include "types.h"
/* s217 POPCNT claim: CPUID leaf1 ECX bit23 gate, execute POPCNT on a
   known value and verify the count. feat1c-face only read the bit. */
static inline bool popcnt_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 23)) != 0; }
static inline bool popcnt_face_ok(u32 max_leaf, u32 leaf1_ecx, u64 count){
    return max_leaf >= 1u && popcnt_face_gate(leaf1_ecx) && count == 32u;
}
bool popcnt_face_init(void);
#endif
