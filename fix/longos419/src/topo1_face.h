#ifndef LONGOS_TOPO1_FACE_H
#define LONGOS_TOPO1_FACE_H
#include "types.h"
/* s210 extended topology level1 face (leaf0B sub1 core level): gated by max leaf >= 0xB.
   CPUID read only. */
static inline u32 topo1_face_shift(u32 eax){ return eax & 31u; }
static inline u32 topo1_face_logical(u32 ebx){ return ebx & 0xFFFFu; }
static inline u32 topo1_face_level(u32 ecx){ return (ecx >> 8) & 0xFFu; }
static inline bool topo1_face_ok(u32 max_leaf, u32 eax, u32 ebx, u32 ecx){
    (void)eax;
    return max_leaf >= 0xBu && topo1_face_logical(ebx) >= 1u && topo1_face_level(ecx) == 2u;
}
bool topo1_face_init(void);
#endif
