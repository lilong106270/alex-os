/* vga_dac.c - s166 VGA DAC claim.
   Silent when all reads float 0xFF; present
   but implausible mask/state is loud. */
#include "vga_dac.h"
#ifndef LONGOS_VGA_DAC_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

bool vga_dac_init(void){
    u8 mask = inb(VGA_DAC_MASK);
    u8 state = inb(VGA_DAC_STATE);
    u8 feature = inb(VGA_DAC_FEATURE);
    if(!vga_dac_present(mask, state, feature))
        return false;   /* absent: silent */
    serial_text("[VGA-DAC] mask=");
    serial_hex32(mask);
    serial_text(" state=");
    serial_hex32(state);
    serial_text(" feature=");
    serial_hex32(feature);
    serial_text(vga_dac_face_ok(mask, state, feature) ?
        " PASS (unverified on real hw)\r\n" :
        " FAIL\r\n");
    return vga_dac_face_ok(mask, state, feature);
}
#endif
