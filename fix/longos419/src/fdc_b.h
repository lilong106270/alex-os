#ifndef LONGOS_FDC_B_H
#define LONGOS_FDC_B_H
#include "types.h"

/* s161 ISA floppy drive B: (unit 1 on the 0x3F0
   82077 controller). fdc.c (s138) reads only unit
   0; the second drive face (DOR motor1/select1,
   RECALIBRATE/SEEK/READ DATA with drive=1) was
   uncovered. Register/command layout as fdc.h. */
#define FDC_B_DOR_MOTOR1 0x20u
#define FDC_B_DOR_SELECT1 0x01u
#define FDC_B_DRIVE 1u
#define FDC_B_MAGIC "ALEXS161"
#define FDC_B_MAGIC_LEN 8u

static inline u8 fdc_b_dor(void){
    return (u8)(FDC_B_DOR_MOTOR1 | 0x08u | 0x04u |
                FDC_B_DOR_SELECT1);
}
static inline u8 fdc_b_head_drive(u8 head){
    return (u8)((head << 2) | FDC_B_DRIVE);
}
static inline bool fdc_b_st0_drive_ok(u8 st0){
    return (st0 & 0xC0u) == 0 && (st0 & 0x03u) == FDC_B_DRIVE;
}
static inline bool fdc_b_magic_ok(const u8 *p){
    const char *m = FDC_B_MAGIC;
    for(u32 i = 0; i < FDC_B_MAGIC_LEN; i++)
        if(p[i] != (u8)m[i]) return false;
    return true;
}
bool fdc_b_init(void);
#endif
