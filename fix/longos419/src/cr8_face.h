#ifndef LONGOS_CR8_FACE_H
#define LONGOS_CR8_FACE_H
#include "types.h"
/* s213 CR8 claim (task-priority register): read-only mov from CR8,
   gated by CPUID max leaf >= 1 (CR8 is architectural in long mode;
   cr_face s170 covered CR0/CR4 only). */
static inline u32 cr8_face_tpr(u64 cr8){ return (u32)(cr8 & 0xFu); }
static inline bool cr8_face_ok(u32 max_leaf, u64 cr8){
    return max_leaf >= 1u && cr8 <= 0xFu;
}
bool cr8_face_init(void);
#endif
