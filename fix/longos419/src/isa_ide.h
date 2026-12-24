#ifndef LONGOS_ISA_IDE_H
#define LONGOS_ISA_IDE_H
#include "types.h"

/* s155 QEMU isa-ide: ISA IDE primary channel
   0x1F0-0x1F7 / 0x3F6. ide.c claims only PCI
   class 0101, so the ISA face was uncovered.
   IDENTIFY DEVICE (0xEC) only; no block device
   is registered. Absent channel floats 0xFF. */
#define ISA_IDE_BASE 0x1F0u
#define ISA_IDE_STATUS (ISA_IDE_BASE + 7u)
#define ISA_IDE_CMD_IDENTIFY 0xECu

static inline bool isa_ide_status_present(u8 status){
    return status != 0xFFu && status != 0x00u;
}
static inline bool isa_ide_drq(u8 status){
    return (status & 0x08u) != 0 && (status & 0x01u) == 0;
}
/* IDENTIFY model words 27..46, byte-swapped ASCII;
   ok when the first word carries printable text. */
static inline bool isa_ide_model_ok(u16 w0){
    u8 hi = (u8)(w0 >> 8), lo = (u8)w0;
    return hi >= 0x20u && hi < 0x7Fu &&
           lo >= 0x20u && lo < 0x7Fu;
}
bool isa_ide_init(void);
#endif
