#ifndef LONGOS_QXL_H
#define LONGOS_QXL_H
#include "types.h"

/* s134 Red Hat QXL paravirtual GPU (PCI 1b36:0100). BAR0 is
   the device RAM (QXLRam header at the ROM's
   ram_header_offset), BAR1 VRAM, BAR2 the ROM, BAR3 the IO
   registers. QXLRom: magic "QXRO", rom_size, major, minor,
   ram_header_offset, modes_offset, log_level, num_surfaces.
   At modes_offset sits QXLModes { num_modes, modes[] } with
   QXLMode { id, x_res, y_res, bits, orientation }. QXLRam
   starts with magic "QXRM" followed by the command, cursor
   and release rings. This step claims the device and reads
   ROM/RAM/modes; the native command ring (memslots, primary
   surface) is not driven yet.
   Clean implementation from the QXL ROM/RAM layout. */
static inline bool qxl_id_match(u16 vendor, u16 device){
    return vendor == 0x1b36 && device == 0x0100;
}
#define QXL_ROM_MAGIC 0x4F525851u   /* "QXRO" little-endian */
#define QXL_RAM_MAGIC 0x41525851u   /* "QXRA" little-endian */
#define QXL_ROM_OFF_MAGIC     0u
#define QXL_ROM_OFF_ID        4u
#define QXL_ROM_OFF_MODES     24u
#define QXL_ROM_OFF_RAM_HDR   44u
#define QXL_ROM_OFF_NSURF     52u
#define QXL_MODE_SIZE         32u
static inline bool qxl_mode_ok(u32 x_res, u32 y_res, u32 bits){
    return x_res >= 320 && x_res <= 8192 &&
           y_res >= 200 && y_res <= 8192 &&
           (bits == 16 || bits == 24 || bits == 32);
}
bool qxl_init(void);
#endif
