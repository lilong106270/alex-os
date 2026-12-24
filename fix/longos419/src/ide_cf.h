#ifndef LONGOS_IDE_CF_H
#define LONGOS_IDE_CF_H
#include "types.h"

/* s157 CompactFlash on the ISA IDE primary channel
   (0x1F0): IDENTIFY DEVICE word 0 is the CF signature
   0x848A (a plain ATA disk reports 0x0040-ish), model
   in words 27..46 byte-swapped ASCII. isa_ide.c (s155)
   claims any IDENTIFY-able disk; the CF face was
   uncovered. IDENTIFY only, no block registration.
   Absent channel / non-CF disk stays silent. */
#define IDE_CF_BASE 0x1F0u
#define IDE_CF_STATUS (IDE_CF_BASE + 7u)
#define IDE_CF_CMD_IDENTIFY 0xECu
#define IDE_CF_SIGNATURE 0x848Au

static inline bool ide_cf_sig_ok(u16 word0){
    return word0 == IDE_CF_SIGNATURE;
}
static inline bool ide_cf_status_present(u8 status){
    return status != 0xFFu && status != 0x00u;
}
static inline bool ide_cf_drq(u8 status){
    return (status & 0x08u) != 0 && (status & 0x01u) == 0;
}
static inline bool ide_cf_model_ok(u16 w0){
    u8 hi = (u8)(w0 >> 8), lo = (u8)w0;
    return hi >= 0x20u && hi < 0x7Fu &&
           lo >= 0x20u && lo < 0x7Fu;
}
bool ide_cf_init(void);
#endif
