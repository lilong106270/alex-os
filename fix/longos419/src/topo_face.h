#ifndef LONGOS_TOPO_FACE_H
#define LONGOS_TOPO_FACE_H
#include "types.h"
/* s175 topology claim: CPUID leaf1 EBX
   max logical processors, CLFLUSH line
   size, initial APIC ID. Read-only cpuid. */
static inline u32 topo_face_logical(u32 ebx){ return (ebx >> 16) & 0xFFu; }
static inline u32 topo_face_clflush(u32 ebx){ return ((ebx >> 8) & 0xFFu) * 8u; }
static inline u32 topo_face_apicid(u32 ebx){ return (ebx >> 24) & 0xFFu; }
static inline bool topo_face_ok(u32 ebx){
    return topo_face_logical(ebx) >= 1u && topo_face_clflush(ebx) > 0;
}
bool topo_face_init(void);
#endif
