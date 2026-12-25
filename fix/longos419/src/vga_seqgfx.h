#ifndef LONGOS_VGA_SEQGFX_H
#define LONGOS_VGA_SEQGFX_H
#include "types.h"
/* s167 VGA sequencer+graphics claim:
   seq index 0x3C4/data 0x3C5 reg00 reset,
   reg02 map mask; gfx index 0x3CE/data
   0x3CF reg06 misc. Indexes saved/restored,
   data never written. Floating FF silent. */
#define VGA_SEQ_INDEX 0x3C4u
#define VGA_SEQ_DATA  0x3C5u
#define VGA_GFX_INDEX 0x3CEu
#define VGA_GFX_DATA  0x3CFu
static inline bool vga_seqgfx_present(u8 rst, u8 mask, u8 misc){
    return !(rst == 0xFFu && mask == 0xFFu && misc == 0xFFu);
}
/* s167 mechanism correction: DISPI/GOP mode
   leaves seq reset/map-mask=0 (rig-diag1
   rst=00 mask=00 misc=05); face = present +
   gfx misc graphics-mode bit, rst/mask
   printed as-is. */
static inline bool vga_seqgfx_face_ok(u8 rst, u8 mask, u8 misc){
    return vga_seqgfx_present(rst, mask, misc) &&
           (misc & 0x01u) != 0 && misc != 0xFFu;
}
bool vga_seqgfx_init(void);
#endif
