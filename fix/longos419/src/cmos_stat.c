/* cmos_stat.c - s169 CMOS status/memory claim. */
#include "cmos_stat.h"
#ifndef LONGOS_CMOS_STAT_HOST_TEST
#include "serial.h"
static u8 cmos_read(u8 reg){
    __asm__ volatile("outb %0,%1" :: "a"((u8)(0x80 | reg)), "Nd"((u16)CMOS_STAT_INDEX));
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"((u16)CMOS_STAT_DATA));
    return v;
}
bool cmos_stat_init(void){
    u8 a = cmos_read(0x0A), b = cmos_read(0x0B), d = cmos_read(0x0D);
    if(!cmos_stat_present(a, b, d)) return false;
    u16 base_kb = (u16)(cmos_read(0x15) | ((u16)cmos_read(0x16) << 8));
    u16 ext_kb = (u16)(cmos_read(0x17) | ((u16)cmos_read(0x18) << 8));
    serial_text("[CMOS-STAT] a="); serial_hex32(a);
    serial_text(" b="); serial_hex32(b);
    serial_text(" d="); serial_hex32(d);
    serial_text(" base="); serial_hex32(base_kb);
    serial_text(" ext="); serial_hex32(ext_kb);
    serial_text(cmos_stat_face_ok(a, b, d, base_kb) ?
        " PASS (unverified on real hw)\r\n" : " FAIL\r\n");
    return cmos_stat_face_ok(a, b, d, base_kb);
}
#endif
