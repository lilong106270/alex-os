/* isa_serial3.c - s158 COM3 UART claim, polled.
   Silent when scratch floats 0xFF (absent);
   present but failing is loud, never fatal. */
#include "isa_serial3.h"
#ifndef ISA_SERIAL3_HOST_TEST
#include "serial.h"

static void outb(u16 p, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}
static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

bool isa_serial3_init(void){
    outb(ISA_SERIAL3_SCRATCH, 0xA5u);
    u8 a = inb(ISA_SERIAL3_SCRATCH);
    if(!isa_serial3_present(a))
        return false;   /* absent: silent */
    outb(ISA_SERIAL3_SCRATCH, 0x5Au);
    u8 b = inb(ISA_SERIAL3_SCRATCH);
    /* 8N1, interrupts off, FIFO on: LSR THRE must set. */
    outb(ISA_SERIAL3_BASE + 1u, 0x00u);
    outb(ISA_SERIAL3_BASE + 3u, 0x80u);
    outb(ISA_SERIAL3_BASE + 0u, 0x01u);
    outb(ISA_SERIAL3_BASE + 1u, 0x00u);
    outb(ISA_SERIAL3_BASE + 3u, 0x03u);
    outb(ISA_SERIAL3_BASE + 2u, 0xC7u);
    u8 lsr = inb(ISA_SERIAL3_LSR);
    serial_text("[ISA-SERIAL3] base=");
    serial_hex32(ISA_SERIAL3_BASE);
    serial_text(" scratch=");
    serial_hex32(a);
    serial_text("/");
    serial_hex32(b);
    serial_text(" lsr=");
    serial_hex32(lsr);
    if(isa_serial3_scratch_ok(a, b) &&
       isa_serial3_lsr_ok(lsr))
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL scratch/lsr (unverified on real hw)\r\n");
    return true;
}
#endif
