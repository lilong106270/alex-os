#ifndef LONGOS_BOCHS_VGA_H
#define LONGOS_BOCHS_VGA_H
#include "types.h"

/* s128 Bochs VGA (QEMU std VGA, PCI 1234:1111) DISPI interface:
   index port 0x1CE, data port 0x1CF, BAR0 = linear framebuffer. */
#define BOCHS_DISPI_INDEX_PORT 0x1CE
#define BOCHS_DISPI_DATA_PORT  0x1CF
#define BOCHS_REG_ID          0x0
#define BOCHS_REG_XRES        0x1
#define BOCHS_REG_YRES        0x2
#define BOCHS_REG_BPP         0x3
#define BOCHS_REG_ENABLE      0x4
#define BOCHS_REG_BANK        0x5
#define BOCHS_REG_VIRT_WIDTH  0x6
#define BOCHS_REG_VIRT_HEIGHT 0x7
#define BOCHS_REG_X_OFFSET    0x8
#define BOCHS_REG_Y_OFFSET    0x9
#define BOCHS_REG_VIDEO_MEMORY_64K 0xA
#define BOCHS_ENABLE_ON       0x01
#define BOCHS_ENABLE_LFB      0x40
#define BOCHS_ENABLE_NOCLEAR  0x80

static inline bool bochs_id_match(u16 vendor, u16 device){
    return vendor == 0x1234 && device == 0x1111;
}
/* DISPI ID reads 0xB0C0..0xB0C5 across Bochs/QEMU generations. */
static inline bool bochs_dispi_id_ok(u16 id){
    return id >= 0xB0C0 && id <= 0xB0C5;
}
static inline bool bochs_bpp_ok(u16 bpp){
    return bpp == 8 || bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32;
}
static inline bool bochs_mode_ok(u16 xres, u16 yres, u16 bpp){
    return xres >= 320 && xres <= 2560 && yres >= 200 && yres <= 1600 &&
           bochs_bpp_ok(bpp);
}
/* Byte offset of pixel (x,y) in a 32bpp LFB with virt_width stride. */
static inline u32 bochs_lfb_off32(u32 virt_width, u32 x, u32 y){
    return (y * virt_width + x) * 4u;
}
bool bochs_vga_init(void);
#endif
