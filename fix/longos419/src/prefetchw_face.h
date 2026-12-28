#ifndef LONGOS_PREFETCHW_FACE_H
#define LONGOS_PREFETCHW_FACE_H
#include "types.h"
/* s220 PREFETCHW claim: CPUID leaf80000001 ECX bit8 gate, execute
   PREFETCHW on an owned static line. */
static inline bool prefetchw_face_gate(u32 ext_ecx){ return (ext_ecx & (1u << 8)) != 0; }
static inline bool prefetchw_face_ok(u32 max_ext, u32 ext_ecx){
    return max_ext >= 0x80000001u && prefetchw_face_gate(ext_ecx);
}
bool prefetchw_face_init(void);
#endif
