/* i8042_status.c - s163 PS/2 controller status
   claim, polled read. Silent when the port floats
   0xFF (absent); present but system flag clear is
   loud. */
#include "i8042_status.h"
#ifndef LONGOS_I8042_STATUS_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}

bool i8042_status_init(void){
    u8 st = inb(I8042_STATUS_PORT);
    if(!i8042_present(st))
        return false;   /* absent: silent */
    serial_text("[I8042] status=");
    serial_hex32(st);
    serial_text(i8042_face_ok(st) ?
        " PASS (unverified on real hw)\r\n" :
        " FAIL\r\n");
    return i8042_face_ok(st);
}
#endif
