/* port92.c - s163 A20 gate claim, polled read.
   Silent when the port floats 0xFF (absent);
   present but A20 off / reset set is loud. */
#include "port92.h"
#ifndef LONGOS_PORT92_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

bool port92_init(void){
    u8 v = inb(PORT92_PORT);
    if(!port92_present(v))
        return false;   /* absent: silent */
    serial_text("[PORT92] val=");
    serial_hex32(v);
    serial_text(port92_face_ok(v) ?
        " PASS (unverified on real hw)\r\n" :
        " FAIL\r\n");
    return port92_face_ok(v);
}
#endif
