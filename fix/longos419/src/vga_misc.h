#ifndef LONGOS_VGA_MISC_H
#define LONGOS_VGA_MISC_H
#include "types.h"

/* s165 VGA misc claim: misc output read 0x3CC
   (bit0 IOAS selects color 0x3Dx addressing)
   plus input status 0x3DA (bit3 vertical
   retrace, bit0 display enable). Resident
   with std VGA; bochs_vga uses only the DISPI
   face, so this claim is read-only: status
   reads, never writes VGA registers.
   Floating 0xFF stays silent.
   Clean implementation from the VGA layout. */
#define VGA_MISC_OUT 0x3CCu
#define VGA_MISC_STATUS 0x3DAu
static inline bool vga_misc_present(u8 misc){
    return misc != 0xFFu;
}
static inline bool vga_misc_color(u8 misc){
    return (misc & 0x01u) != 0;
}
static inline bool vga_misc_status_ok(u8 st){
    return st != 0xFFu;
}
static inline bool vga_misc_face_ok(u8 misc, u8 st){
    return vga_misc_present(misc) &&
           vga_misc_color(misc) &&
           vga_misc_status_ok(st);
}
bool vga_misc_init(void);
#endif
