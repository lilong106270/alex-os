/* port61.c - s165 port 0x61 refresh claim.
   Silent when floating 0xFF; present but
   never toggling is loud. */
#include "port61.h"
#ifndef LONGOS_PORT61_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

bool port61_init(void){
    u8 first = inb(PORT61_IO);
    if(!port61_present(first))
        return false;   /* absent: silent */
    bool toggled = false;
    u8 last = first;
    for(u32 i = 0; i < 100000 && !toggled; i++){
        last = inb(PORT61_IO);
        toggled = port61_toggled(first, last);
    }
    serial_text("[PORT61] val=");
    serial_hex32(first);
    serial_text(":");
    serial_hex32(last);
    serial_text(port61_face_ok(first, toggled) ?
        " PASS (unverified on real hw)\r\n" :
        " FAIL\r\n");
    return port61_face_ok(first, toggled);
}
#endif
