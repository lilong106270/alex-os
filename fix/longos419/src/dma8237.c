/* dma8237.c - s164 DMA status/mask read claim.
   Silent when all four ports float 0xFF. */
#include "dma8237.h"
#ifndef LONGOS_DMA8237_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

bool dma8237_init(void){
    u8 mm = inb(DMA8237_M_MASK);
    u8 sm = inb(DMA8237_S_MASK);
    u8 ms = inb(DMA8237_M_STATUS);
    u8 ss = inb(DMA8237_S_STATUS);
    if(!dma8237_face_ok(ms, mm, ss, sm))
        return false;   /* absent: silent */
    serial_text("[DMA8237] mask=");
    serial_hex32(mm);
    serial_text(":");
    serial_hex32(sm);
    serial_text(" status=");
    serial_hex32(ms);
    serial_text(":");
    serial_hex32(ss);
    serial_text(" PASS (unverified on real hw)\r\n");
    return true;
}
#endif
