#ifndef LONGOS_LZCNT_FACE_H
#define LONGOS_LZCNT_FACE_H
#include "types.h"
/* s218 LZCNT claim: CPUID leaf 0x80000001 ECX bit5 gate, execute
   LZCNT on a known value and verify the count. extecx-face (s180)
   only read the bit. */
static inline bool lzcnt_face_gate(u32 ext_ecx){ return (ext_ecx & (1u << 5)) != 0; }
static inline bool lzcnt_face_ok(u32 max_ext, u32 ext_ecx, u64 count){
    return max_ext >= 0x80000001u && lzcnt_face_gate(ext_ecx) && count == 15u;
}
bool lzcnt_face_init(void);
#endif
