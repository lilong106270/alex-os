#ifndef LONGOS_CR_FACE_H
#define LONGOS_CR_FACE_H
#include "types.h"
/* s170 control-register claim: CR0
   PE(bit0)+PG(bit31), CR4 PAE(bit5)
   (PSE bit4 printed in raw value).
   smp uses CR internally; claim face
   uncovered. Read-only: mov from CR,
   never writes CR. Mismatch silent
   only via FAIL line. */
static inline bool cr_face_cr0_ok(u64 cr0){
    return (cr0 & (1ull << 0)) != 0 &&
           (cr0 & (1ull << 31)) != 0;
}
static inline bool cr_face_cr4_ok(u64 cr4){
    return (cr4 & (1ull << 5)) != 0;
}
static inline bool cr_face_ok(u64 cr0, u64 cr4){
    return cr_face_cr0_ok(cr0) && cr_face_cr4_ok(cr4);
}
bool cr_face_init(void);
#endif
