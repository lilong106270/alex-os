#ifndef LONGOS_XSAVESIZE_FACE_H
#define LONGOS_XSAVESIZE_FACE_H
#include "types.h"
/* s179 xsave-size claim: CPUID leaf 0xD sub0
   EAX valid XCR0 bits, EBX enabled XSAVE area
   size, ECX max size; gated by leaf1 ECX
   XSAVE bit26. Read-only cpuid, no XCR0 write. */
static inline bool xsavesize_face_gate(u32 leaf1_ecx){ return (leaf1_ecx & (1u << 26)) != 0; }
static inline u32 xsavesize_face_valid(u32 eax){ return eax; }
static inline u32 xsavesize_face_enabled(u32 ebx){ return ebx; }
static inline u32 xsavesize_face_max(u32 ecx){ return ecx; }
static inline bool xsavesize_face_ok(u32 max_leaf, u32 leaf1_ecx, u32 ebx, u32 ecx){
    return max_leaf >= 0xDu && xsavesize_face_gate(leaf1_ecx) &&
           xsavesize_face_enabled(ebx) >= 512u &&
           xsavesize_face_max(ecx) >= xsavesize_face_enabled(ebx);
}
bool xsavesize_face_init(void);
#endif
