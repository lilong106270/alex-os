#ifndef LONGOS_VGA_ATTR_H
#define LONGOS_VGA_ATTR_H
#include "types.h"
/* s168 VGA attribute controller claim:
   0x3C0 index write / 0x3C1 data read,
   flip-flop reset by reading 0x3DA.
   Index written with PAS bit5 set so the
   display stays enabled; PAS restored
   after. s165 misc/status, s166 DAC,
   s167 CRTC/seqgfx; attr face uncovered.
   Read-only data: never writes attr data.
   All-FF (floating) stays silent. */
#define VGA_ATTR_INDEX 0x3C0u
#define VGA_ATTR_DATA  0x3C1u
#define VGA_ATTR_RESET 0x3DAu
#define VGA_ATTR_PAS   0x20u
static inline bool vga_attr_present(u8 mode, u8 over, u8 plane, u8 sel){
    return !(mode == 0xFFu && over == 0xFFu &&
             plane == 0xFFu && sel == 0xFFu);
}
static inline bool vga_attr_face_ok(u8 mode, u8 over, u8 plane, u8 sel){
    return vga_attr_present(mode, over, plane, sel);
}
bool vga_attr_init(void);
#endif
