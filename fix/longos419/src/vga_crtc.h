#ifndef LONGOS_VGA_CRTC_H
#define LONGOS_VGA_CRTC_H
#include "types.h"
/* s167 VGA CRTC claim: index 0x3D4 / data
   0x3D5, reg00 HTOTAL, reg01 HDE, reg12
   VDE-low. bochs_vga uses DISPI only, s165
   misc/status, s166 DAC; CRTC timing read
   face uncovered. Index saved/restored,
   data never written. Floating FF silent. */
#define VGA_CRTC_INDEX 0x3D4u
#define VGA_CRTC_DATA  0x3D5u
static inline bool vga_crtc_present(u8 ht, u8 hde, u8 vde){
    return !(ht == 0xFFu && hde == 0xFFu && vde == 0xFFu);
}
/* s167 mechanism correction: DISPI/GOP mode
   leaves HTOTAL=0 (rig-diag1 ht=00 hde=9F
   vde=1F); face = present + HDE/VDE live,
   HTOTAL printed as-is. */
static inline bool vga_crtc_face_ok(u8 ht, u8 hde, u8 vde){
    return vga_crtc_present(ht, hde, vde) &&
           ht != 0xFFu && hde != 0 && vde != 0;
}
bool vga_crtc_init(void);
#endif
