/* pc_testdev.c - s151 QEMU pc-testdev (ISA IO
   0xE0 latch / 0xE8 byte latch / 0x2000 irq),
   polled. Absent port floats 0xFF: pattern
   readback mismatch stays silent. Present but
   byte/irq mismatch is loud, never fatal. */
#include "pc_testdev.h"
#ifndef PC_TESTDEV_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u32 inl(u16 p){ u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outl(u16 p, u32 v){ __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }

bool pc_testdev_init(void){
    outl(PC_TESTDEV_IOPORT, PC_TESTDEV_PATTERN);
    u32 latch = inl(PC_TESTDEV_IOPORT);
    if(!pc_testdev_latch_ok(PC_TESTDEV_PATTERN, latch))
        return false;   /* absent: silent */
    /* byte latch offset 0: +1 is 0xE9, the
       isa-debugcon convention address */
    outb(PC_TESTDEV_BYTE, 0x5A);
    u8 byte1 = inb(PC_TESTDEV_BYTE);
    u8 irq0 = inb(PC_TESTDEV_IRQ);
    serial_text("[PC-TESTDEV] latch=");
    serial_hex32(latch);
    serial_text(" byte=");
    serial_hex32(byte1);
    serial_text(" irq=");
    serial_hex32(irq0);
    if(pc_testdev_byte_ok(0x5A, byte1) && irq0 == 0)
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL byte/irq (unverified on real hw)\r\n");
    return true;
}
#endif
