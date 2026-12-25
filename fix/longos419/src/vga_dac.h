#ifndef LONGOS_VGA_DAC_H
#define LONGOS_VGA_DAC_H
#include "types.h"

/* s166 VGA DAC claim: PEL mask read 0x3C6,
   DAC state read 0x3C7 (bits0-1: write/read
   mode), feature control read 0x3CA.
   Resident with std VGA; bochs_vga uses
   only the DISPI face and s165 reads only
   misc/status, so this claim is read-only:
   mask/state/feature reads, never writes
   DAC or palette registers. All-floating
   reads stay silent. Clean implementation
   from the VGA DAC layout. */
#define VGA_DAC_MASK    0x3C6u
#define VGA_DAC_STATE   0x3C7u
#define VGA_DAC_FEATURE 0x3CAu
static inline bool vga_dac_present(u8 mask, u8 state,
                                   u8 feature){
    return !(mask == 0xFFu && state == 0xFFu &&
             feature == 0xFFu);
}
static inline bool vga_dac_mask_ok(u8 mask){
    /* s166 rig diag: QEMU std VGA in GOP mode
       reads PEL mask 0x00, not the classic
       0xFF reset value; mask is printed, the
       present/state/feature face decides. */
    (void)mask;
    return true;
}
static inline bool vga_dac_state_ok(u8 state){
    return state != 0xFFu && (state & 0xFCu) == 0;
}
static inline bool vga_dac_feature_ok(u8 feature){
    return feature != 0xFFu;
}
static inline bool vga_dac_face_ok(u8 mask, u8 state,
                                   u8 feature){
    return vga_dac_present(mask, state, feature) &&
           vga_dac_mask_ok(mask) &&
           vga_dac_state_ok(state) &&
           vga_dac_feature_ok(feature);
}
bool vga_dac_init(void);
#endif
