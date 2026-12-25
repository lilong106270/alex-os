/* pit8254.c - s164 PIT channel 0 readback claim.
   Silent when status floats 0xFF (absent);
   present but stopped/BCD is loud. */
#include "pit8254.h"
#ifndef LONGOS_PIT8254_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static void outb(u16 p, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}
static u16 latch_count(void){
    outb(PIT8254_CMD, 0x00);   /* latch ch0 count */
    u8 lo = inb(PIT8254_CH0);
    u8 hi = inb(PIT8254_CH0);
    return (u16)(lo | ((u16)hi << 8));
}

bool pit8254_init(void){
    outb(PIT8254_CMD, 0xC2);   /* readback ch0 */
    u8 st = inb(PIT8254_CH0);
    if(!pit8254_present(st))
        return false;   /* absent: silent */
    u8 lo = inb(PIT8254_CH0);
    u8 hi = inb(PIT8254_CH0);
    u16 a = (u16)(lo | ((u16)hi << 8));
    for(volatile u32 i = 0; i < 200000; i++) { }
    u16 b = latch_count();
    serial_text("[PIT8254] status=");
    serial_hex32(st);
    serial_text(" count=");
    serial_hex32(a);
    serial_text(":");
    serial_hex32(b);
    serial_text(pit8254_face_ok(st, a, b) ?
        " PASS (unverified on real hw)\r\n" :
        " FAIL\r\n");
    return pit8254_face_ok(st, a, b);
}
#endif
