#ifndef LONGOS_IDE_CD_H
#define LONGOS_IDE_CD_H
#include "types.h"

/* s158 ATAPI CD-ROM on the ISA IDE primary channel
   (0x1F0), master or slave. isa_ide.c (s155) and
   ide_cf.c (s157) cover IDENTIFY DEVICE disk/CF;
   the PACKET face was uncovered. An ATAPI device
   signs LBA mid/high 0x14/0xEB after selection and
   answers IDENTIFY PACKET DEVICE (0xA1): word 0
   bits 15:14 = 10b (ATAPI), bits 12:8 = device
   type (5 = CD-ROM), model in words 27..46.
   IDENTIFY PACKET only, no block registration and
   no PACKET commands. Non-ATAPI / absent is silent. */
#define IDE_CD_BASE 0x1F0u
#define IDE_CD_STATUS (IDE_CD_BASE + 7u)
#define IDE_CD_CMD_IDENTIFY_PACKET 0xA1u
#define IDE_CD_SIG_MID 0x14u
#define IDE_CD_SIG_HIGH 0xEBu

static inline bool ide_cd_sig_ok(u8 mid, u8 high){
    return mid == IDE_CD_SIG_MID &&
           high == IDE_CD_SIG_HIGH;
}
static inline bool ide_cd_status_present(u8 status){
    return status != 0xFFu && status != 0x00u;
}
static inline bool ide_cd_drq(u8 status){
    return (status & 0x08u) != 0 && (status & 0x01u) == 0;
}
static inline bool ide_cd_word0_ok(u16 word0){
    return (word0 & 0xC000u) == 0x8000u &&
           ((word0 >> 8) & 0x1Fu) == 5u;
}
static inline bool ide_cd_model_ok(u16 w0){
    u8 hi = (u8)(w0 >> 8), lo = (u8)w0;
    return hi >= 0x20u && hi < 0x7Fu &&
           lo >= 0x20u && lo < 0x7Fu;
}
bool ide_cd_init(void);
#endif
