/* vga_misc.c - s165 VGA misc/status claim.
   Silent when misc floats 0xFF; present but
   mono/floating status is loud. */
#include "vga_misc.h"
#ifndef LONGOS_VGA_MISC_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

bool vga_misc_init(void){
    u8 misc = inb(VGA_MISC_OUT);
    if(!vga_misc_present(misc))
        return false;   /* absent: silent */
    u8 st = inb(VGA_MISC_STATUS);
    serial_text("[VGA-MISC] misc=");
    serial_hex32(misc);
    serial_text(" status=");
    serial_hex32(st);
    serial_text(vga_misc_face_ok(misc, st) ?
        " PASS (unverified on real hw)\r\n" :
        " FAIL\r\n");
    return vga_misc_face_ok(misc, st);
}
#endif
