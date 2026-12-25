#ifndef LONGOS_RFLAGS_FACE_H
#define LONGOS_RFLAGS_FACE_H
#include "types.h"
/* s174 RFLAGS claim: reserved bit1, DF,
   IOPL, IF printed. s170 covered CR0/CR4
   only. Read-only pushfq/pop. */
static inline bool rflags_face_ok(u64 f){
    return (f & (1ull << 1)) != 0 &&
           (f & (1ull << 10)) == 0 &&
           (f & (3ull << 12)) == 0;
}
bool rflags_face_init(void);
#endif
