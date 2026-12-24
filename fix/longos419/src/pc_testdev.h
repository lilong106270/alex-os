#ifndef LONGOS_PC_TESTDEV_H
#define LONGOS_PC_TESTDEV_H
#include "types.h"

/* s151 QEMU pc-testdev: ISA test device at IO
   0x200. Pre-registered hypothesis: same test
   header protocol as s150 pci-testdev over IO
   ports (+0 test write-only, +1 width, +4 offset
   u32, +8 data, +0xC count u32; data marked 0xFA
   on match). Rig diag dump falsifies or confirms. */
#define PC_TESTDEV_BASE   0x200u
#define PC_TESTDEV_TEST   0x00u
#define PC_TESTDEV_WIDTH  0x01u
#define PC_TESTDEV_OFFSET 0x04u
#define PC_TESTDEV_DATA   0x08u
#define PC_TESTDEV_COUNT  0x0Cu
#define PC_TESTDEV_DATAMATCH 0xFAu
#define PC_TESTDEV_NOMATCH   0xCEu

static inline bool pc_testdev_width_ok(u8 w){
    return w == 1u || w == 2u || w == 4u;
}
static inline bool pc_testdev_offset_ok(u32 off){
    return off >= 0x20u && off < 0x1000u;
}
static inline bool pc_testdev_absent(u8 b0, u8 b1, u8 b2, u8 b3){
    return b0 == 0xFFu && b1 == 0xFFu &&
           b2 == 0xFFu && b3 == 0xFFu;
}
bool pc_testdev_init(void);
#endif
