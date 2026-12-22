#ifndef LONGOS_VMSVGA_H
#define LONGOS_VMSVGA_H
#include "types.h"

/* s132 VMware SVGA II (PCI 15ad:0405). BAR0 I/O index/value
   port pair at +0/+1 (dword accesses), BAR1 framebuffer,
   BAR2 FIFO. Registers: ID 0 (negotiate 0x90000002),
   ENABLE 1, WIDTH 2, HEIGHT 3, MAX_WIDTH 4, MAX_HEIGHT 5,
   DEPTH 6, BITS_PER_PIXEL 7, BYTES_PER_LINE 12, FB_START 13,
   FB_OFFSET 14, VRAM_SIZE 15, FB_SIZE 16, CAPABILITIES 17.
   Clean implementation from the SVGA register layout. */
#define VMSVGA_REG_ID 0u
#define VMSVGA_REG_ENABLE 1u
#define VMSVGA_REG_WIDTH 2u
#define VMSVGA_REG_HEIGHT 3u
#define VMSVGA_REG_MAX_WIDTH 4u
#define VMSVGA_REG_MAX_HEIGHT 5u
#define VMSVGA_REG_DEPTH 6u
#define VMSVGA_REG_BPP 7u
#define VMSVGA_REG_BYTES_PER_LINE 12u
#define VMSVGA_REG_FB_OFFSET 14u
#define VMSVGA_REG_VRAM_SIZE 15u
#define VMSVGA_REG_FB_SIZE 16u
#define VMSVGA_REG_CAPABILITIES 17u
#define VMSVGA_ID_2 0x90000002u
#define VMSVGA_ID_1 0x90000001u
#define VMSVGA_ID_0 0x90000000u

static inline bool vmsvga_id_match(u16 vendor, u16 device){
    return vendor == 0x15ad && device == 0x0405;
}
static inline bool vmsvga_id_ok(u32 id){
    return id == VMSVGA_ID_2 || id == VMSVGA_ID_1 ||
           id == VMSVGA_ID_0;
}
/* Byte offset of a 32bpp pixel inside the framebuffer. */
static inline u32 vmsvga_pixel_off(u32 fb_offset,
                                   u32 bytes_per_line,
                                   u32 x, u32 y){
    return fb_offset + y * bytes_per_line + x * 4u;
}
static inline bool vmsvga_mode_fits(u32 w, u32 h,
                                    u32 max_w, u32 max_h){
    return w > 0 && h > 0 && w <= max_w && h <= max_h;
}
bool vmsvga_init(void);
#endif
