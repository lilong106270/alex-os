#ifndef LONGOS_XSTATE_FACE_H
#define LONGOS_XSTATE_FACE_H
#include "types.h"
/* s178 xstate claim: CPUID leaf1 ECX XSAVE
   gate + leaf 0xD sub1 EAX XSAVEOPT(bit0)/
   XSAVES(bit3). Read-only cpuid, no XCR0. */
static inline bool xstate_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 26)) != 0; }
static inline bool xstate_face_xsaveopt(u32 eax){ return (eax & (1u << 0)) != 0; }
static inline bool xstate_face_xsaves(u32 eax){ return (eax & (1u << 3)) != 0; }
static inline bool xstate_face_ok(u32 max_leaf, u32 leaf1_ecx, u32 eax){
    return max_leaf >= 0xDu && xstate_face_gate(leaf1_ecx) &&
           (xstate_face_xsaveopt(eax) || xstate_face_xsaves(eax));
}
bool xstate_face_init(void);
#endif
