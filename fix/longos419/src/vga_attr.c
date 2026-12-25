/* vga_attr.c - s168 VGA attribute controller claim. */
#include "vga_attr.h"
#ifndef LONGOS_VGA_ATTR_HOST_TEST
#include "serial.h"
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u8 attr_read(u8 reg){
    (void)inb(VGA_ATTR_RESET); /* flip-flop -> index */
    outb(VGA_ATTR_INDEX, (u8)(reg | VGA_ATTR_PAS));
    return inb(VGA_ATTR_DATA);
}
bool vga_attr_init(void){
    u8 mode = attr_read(0x10), over = attr_read(0x11);
    u8 plane = attr_read(0x12), sel = attr_read(0x14);
    (void)inb(VGA_ATTR_RESET);
    outb(VGA_ATTR_INDEX, VGA_ATTR_PAS); /* restore PAS */
    if(!vga_attr_present(mode, over, plane, sel)) return false;
    serial_text("[VGA-ATTR] mode="); serial_hex32(mode);
    serial_text(" over="); serial_hex32(over);
    serial_text(" plane="); serial_hex32(plane);
    serial_text(" sel="); serial_hex32(sel);
    serial_text(vga_attr_face_ok(mode, over, plane, sel) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return vga_attr_face_ok(mode, over, plane, sel);
}
#endif
