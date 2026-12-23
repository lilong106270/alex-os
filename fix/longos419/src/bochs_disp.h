#ifndef LONGOS_BOCHS_DISP_H
#define LONGOS_BOCHS_DISP_H
#include "types.h"

/* s139 bochs-display (PCI 1234:1111, class 03 subclass
   80 Display controller; std VGA is subclass 00): BAR0
   linear framebuffer, BAR2 MMIO with DISPI registers at
   offset 0x500, each a 16-bit register at stride 2.
   DISPI register numbers match the Bochs DISPI layout
   (ID 0, XRES 1, YRES 2, BPP 3, ENABLE 4, VIRT_WIDTH 6,
   VIRT_HEIGHT 7, X_OFFSET 8, Y_OFFSET 9). Clean
   implementation from the DISPI register layout. */
#define BDISP_MMIO_DISPI_OFF 0x500u
#define BDISP_REG_ID          0x0u
#define BDISP_REG_XRES        0x1u
#define BDISP_REG_YRES        0x2u
#define BDISP_REG_BPP         0x3u
#define BDISP_REG_ENABLE      0x4u
#define BDISP_REG_VIRT_WIDTH  0x6u
#define BDISP_REG_VIRT_HEIGHT 0x7u
#define BDISP_REG_X_OFFSET    0x8u
#define BDISP_REG_Y_OFFSET    0x9u
#define BDISP_ENABLE_ON       0x01u
#define BDISP_ENABLE_LFB      0x40u
#define BDISP_ENABLE_NOCLEAR  0x80u
static inline bool bdisp_id_match(u16 vendor, u16 device,
                                  u8 class_code, u8 subclass){
    return vendor == 0x1234 && device == 0x1111 &&
           class_code == 0x03 && subclass == 0x80;
}
static inline u32 bdisp_reg_off(u32 reg){
    return BDISP_MMIO_DISPI_OFF + reg * 2u;
}
static inline bool bdisp_dispi_id_ok(u16 id){
    return id >= 0xB0C0 && id <= 0xB0C5;
}
static inline u32 bdisp_lfb_off32(u32 virt_width, u32 x, u32 y){
    return (y * virt_width + x) * 4u;
}
bool bochs_disp_init(void);
#endif
