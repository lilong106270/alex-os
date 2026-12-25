/* pic8259.c - s164 PIC IMR/ISR read claim.
   Silent when ISR floats 0xFF (absent). */
#include "pic8259.h"
#ifndef LONGOS_PIC8259_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static void outb(u16 p, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}

bool pic8259_init(void){
    u8 imr_m = inb(PIC8259_M_DATA);
    u8 imr_s = inb(PIC8259_S_DATA);
    outb(PIC8259_M_CMD, 0x0B);   /* OCW3: read ISR */
    outb(PIC8259_S_CMD, 0x0B);
    u8 isr_m = inb(PIC8259_M_CMD);
    u8 isr_s = inb(PIC8259_S_CMD);
    outb(PIC8259_M_CMD, 0x0A);   /* restore IRR */
    outb(PIC8259_S_CMD, 0x0A);
    if(!pic8259_face_ok(isr_m, isr_s))
        return false;   /* absent: silent */
    serial_text("[PIC8259] imr=");
    serial_hex32(imr_m);
    serial_text(":");
    serial_hex32(imr_s);
    serial_text(" isr=");
    serial_hex32(isr_m);
    serial_text(":");
    serial_hex32(isr_s);
    serial_text(" PASS (unverified on real hw)\r\n");
    return true;
}
#endif
