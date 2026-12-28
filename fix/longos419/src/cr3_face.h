#ifndef LONGOS_CR3_FACE_H
#define LONGOS_CR3_FACE_H
#include "types.h"
/* s214 CR3 claim: read-only mov from CR3 (page-table base),
   gated by CPUID max leaf >= 1 (CR3 is architectural in long mode;
   cr_face s170 covered CR0/CR4, cr8_face s213 covered CR8). */
static inline u64 cr3_face_base(u64 cr3){ return cr3 & ~0xFFFull; }
static inline bool cr3_face_ok(u32 max_leaf, u64 cr3){
    return max_leaf >= 1u && cr3_face_base(cr3) != 0;
}
bool cr3_face_init(void);
#endif
