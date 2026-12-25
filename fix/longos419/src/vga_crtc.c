/* vga_crtc.c - s167 VGA CRTC claim. */
#include "vga_crtc.h"
#ifndef LONGOS_VGA_CRTC_HOST_TEST
#include "serial.h"
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u8 crtc_read(u8 reg){ outb(VGA_CRTC_INDEX, reg); return inb(VGA_CRTC_DATA); }
bool vga_crtc_init(void){
    u8 saved = inb(VGA_CRTC_INDEX);
    u8 ht = crtc_read(0x00), hde = crtc_read(0x01), vde = crtc_read(0x12);
    outb(VGA_CRTC_INDEX, saved);
    if(!vga_crtc_present(ht, hde, vde)) return false;
    serial_text("[VGA-CRTC] ht="); serial_hex32(ht);
    serial_text(" hde="); serial_hex32(hde);
    serial_text(" vde="); serial_hex32(vde);
    serial_text(vga_crtc_face_ok(ht, hde, vde) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return vga_crtc_face_ok(ht, hde, vde);
}
#endif
