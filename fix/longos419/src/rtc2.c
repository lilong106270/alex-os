/* rtc2.c - s157 second RTC claim, polled read.
   Silent when the port floats 0xFF (absent);
   present but invalid time/VRT is loud. */
#include "rtc2.h"
#ifndef RTC2_HOST_TEST
#include "serial.h"

static void outb(u16 p, u8 v){
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}
static u8 inb(u16 p){
    u8 v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static u8 rtc2_read(u8 reg){
    outb(RTC2_INDEX, reg);
    return inb(RTC2_DATA);
}

bool rtc2_init(void){
    u8 reg_d = rtc2_read(RTC2_REG_D);
    if(!rtc2_present(reg_d))
        return false;   /* absent: silent */
    /* Wait out update-in-progress so the time fields
       are a consistent snapshot (bounded). */
    for(u32 i = 0; i < 1000000; i++)
        if(!(rtc2_read(RTC2_REG_A) & RTC2_A_UIP)) break;
    u8 sec = rtc2_read(RTC2_REG_SEC);
    u8 min = rtc2_read(RTC2_REG_MIN);
    u8 hour = rtc2_read(RTC2_REG_HOUR);
    u8 reg_b = rtc2_read(RTC2_REG_B);
    serial_text("[RTC2] time=");
    serial_hex32(hour);
    serial_text(":");
    serial_hex32(min);
    serial_text(":");
    serial_hex32(sec);
    serial_text(" b=");
    serial_hex32(reg_b);
    serial_text(" d=");
    serial_hex32(reg_d);
    if(rtc2_vrt_ok(reg_d) &&
       rtc2_time_ok(sec, min, hour, reg_b))
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL time/vrt (unverified on real hw)\r\n");
    return true;
}
#endif
