/* vga_seqgfx.c - s167 VGA seq/gfx claim. */
#include "vga_seqgfx.h"
#ifndef LONGOS_VGA_SEQGFX_HOST_TEST
#include "serial.h"
static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
bool vga_seqgfx_init(void){
    u8 sidx = inb(VGA_SEQ_INDEX), gidx = inb(VGA_GFX_INDEX);
    outb(VGA_SEQ_INDEX, 0x00); u8 rst = inb(VGA_SEQ_DATA);
    outb(VGA_SEQ_INDEX, 0x02); u8 mask = inb(VGA_SEQ_DATA);
    outb(VGA_GFX_INDEX, 0x06); u8 misc = inb(VGA_GFX_DATA);
    outb(VGA_SEQ_INDEX, sidx); outb(VGA_GFX_INDEX, gidx);
    if(!vga_seqgfx_present(rst, mask, misc)) return false;
    serial_text("[VGA-SEQGFX] rst="); serial_hex32(rst);
    serial_text(" mask="); serial_hex32(mask);
    serial_text(" misc="); serial_hex32(misc);
    serial_text(vga_seqgfx_face_ok(rst, mask, misc) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return vga_seqgfx_face_ok(rst, mask, misc);
}
#endif
