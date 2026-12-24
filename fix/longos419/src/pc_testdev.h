#ifndef LONGOS_PC_TESTDEV_H
#define LONGOS_PC_TESTDEV_H
#include "types.h"

/* s151 QEMU pc-testdev: ISA KVM test device.
   Pre-registered 0x200 test-header hypothesis was
   falsified by rig diag1-5 (no decode at 0x200 on
   q35 or i440fx, IO scan clean); the QEMU model
   register map is: 0xE0 ioport data latch (4B),
   0xE4 flush page, 0xE8 ioport-byte latch (4B,
   byte-split accesses), 0x2000 irq lines (24B,
   read 0), iomem window 0xFF000000 (64K). */
#define PC_TESTDEV_IOPORT 0xE0u
#define PC_TESTDEV_FLUSH  0xE4u
#define PC_TESTDEV_BYTE   0xE8u
#define PC_TESTDEV_IRQ    0x2000u
#define PC_TESTDEV_PATTERN 0xA151C0DEu

static inline bool pc_testdev_latch_ok(u32 written, u32 readback){
    return written == readback && written != 0xFFFFFFFFu;
}
static inline bool pc_testdev_byte_ok(u8 written, u8 readback){
    return written == readback && written != 0xFFu;
}
bool pc_testdev_init(void);
#endif
