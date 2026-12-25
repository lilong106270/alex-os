#ifndef LONGOS_DR_FACE_H
#define LONGOS_DR_FACE_H
#include "types.h"
/* s171 debug-register claim: DR6/DR7
   read face. lx entry borrows DR0 as
   scratch; DR6/DR7 claim uncovered.
   Read-only: mov from DR, never writes
   DR. DR7 reserved bit10 reads 1. */
static inline bool dr_face_dr7_ok(u64 dr7){
    return (dr7 & (1ull << 10)) != 0;
}
static inline bool dr_face_dr6_ok(u64 dr6){
    return dr6 != 0xFFFFFFFFFFFFFFFFull;
}
static inline bool dr_face_ok(u64 dr6, u64 dr7){
    return dr_face_dr6_ok(dr6) && dr_face_dr7_ok(dr7);
}
bool dr_face_init(void);
#endif
