/* debugcon.c - s149 isa-debugcon (Bochs/QEMU debug
   port 0xE9). Presence gate is the QEMU readback
   byte; absent port floats 0xFF and stays silent.
   Writes a marker string to the host chardev.
   Real-hardware E9 decode unverified, stated. */
#include "debugcon.h"
#ifndef DEBUGCON_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

bool debugcon_init(void){
    u8 v = inb(DEBUGCON_PORT);
    if(!debugcon_present(v)) return false;  /* absent: silent */
    static const char msg[] = "ALEXS149\r\n";
    for(u32 k = 0; msg[k]; k++) outb(DEBUGCON_PORT, (u8)msg[k]);
    serial_text("[DEBUGCON] port=");
    serial_hex32(DEBUGCON_PORT);
    serial_text(" readback=");
    serial_hex32(v);
    serial_text(" PASS (unverified on real hw)\r\n");
    return true;
}
#endif
