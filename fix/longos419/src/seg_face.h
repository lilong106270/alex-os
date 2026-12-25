#ifndef LONGOS_SEG_FACE_H
#define LONGOS_SEG_FACE_H
#include "types.h"
/* s173 segment claim: CS/SS/DS/ES/FS/GS
   selectors + TR/LDTR. kernel.c/smp.c
   load TR 0x28 internally; s171 covered
   GDTR/IDTR and DR6/DR7 only.
   Read-only mov from seg / str / sldt. */
static inline bool seg_face_ok(u32 cs, u32 ss, u32 tr){
    return cs != 0 && (cs & 3u) == 0 &&
           ss != 0 && (ss & 3u) == 0 &&
           tr != 0 && (tr & 3u) == 0;
}
bool seg_face_init(void);
#endif
