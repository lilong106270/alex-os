#ifndef LONGOS_DESC_FACE_H
#define LONGOS_DESC_FACE_H
#include "types.h"
/* s171 descriptor-table claim: GDTR and
   IDTR limit+base via sgdt/sidt. idt/smp
   load them internally; claim face
   uncovered. Read-only: never writes
   GDT/IDT. Mismatch prints FAIL. */
static inline bool desc_face_table_ok(u16 limit, u64 base){
    return limit >= 0x37u && base != 0;
}
static inline bool desc_face_ok(u16 glimit, u64 gbase,
                                u16 ilimit, u64 ibase){
    return desc_face_table_ok(glimit, gbase) &&
           desc_face_table_ok(ilimit, ibase);
}
bool desc_face_init(void);
#endif
