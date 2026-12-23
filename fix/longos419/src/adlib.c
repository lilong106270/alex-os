/* adlib.c - s133 Yamaha YM3812 OPL2 (AdLib ISA 0x388).
   Timer-based detection, then a short 440 Hz channel-0 tone
   as the selftest. Absent hardware is silent; present is
   loud, never fatal. */
#include "adlib.h"
#ifndef ADLIB_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }

/* Port 0x80 reads are the classic ~1us ISA delay. */
static void ad_delay(u32 us){
    for(u32 i = 0; i < us; i++) (void)inb(0x80);
}
static void ad_write(u8 reg, u8 val){
    outb(ADLIB_PORT_ADDR, reg);
    ad_delay(4);
    outb(ADLIB_PORT_DATA, val);
    ad_delay(24);
}

bool adlib_init(void){
    /* Clear timer flags; absent hardware floats at 0xFF. */
    ad_write(0x04, 0x60);
    ad_write(0x04, 0x80);
    u8 st1 = inb(ADLIB_PORT_ADDR);
    if(!adlib_status_clear(st1)) return false;
    ad_write(0x02, 0xFF);              /* timer1 count */
    ad_write(0x04, 0x21);              /* start timer1 */
    ad_delay(200);                     /* > 80us tick */
    u8 st2 = inb(ADLIB_PORT_ADDR);
    ad_write(0x04, 0x60);
    ad_write(0x04, 0x80);
    if(!adlib_timer_fired(st2)){
        serial_text("[ADLIB] FAIL timer st1=");
        serial_hex32(st1);
        serial_text(" st2=");
        serial_hex32(st2);
        serial_text("\r\n");
        return false;
    }
    /* Channel 0 tone, 440 Hz, ~200ms, then key off. */
    ad_write(0x01, 0x20);              /* waveform select on */
    ad_write(0x20, 0x01);              /* modulator mult 1 */
    ad_write(0x23, 0x01);              /* carrier mult 1 */
    ad_write(0x40, 0x10);              /* modulator level */
    ad_write(0x43, 0x00);              /* carrier level max */
    ad_write(0x60, 0xF0);
    ad_write(0x63, 0xF0);
    ad_write(0x80, 0x77);
    ad_write(0x83, 0x77);
    u32 fnum = adlib_fnum(440, 4);
    ad_write(0xA0, (u8)fnum);
    ad_write(0xB0, adlib_keyon_reg(4, fnum));
    ad_write(0xC0, 0x00);
    ad_delay(200000);
    ad_write(0xB0, (u8)(adlib_keyon_reg(4, fnum) & ~0x20u));
    serial_text("[ADLIB] PASS opl2 timer st2=");
    serial_hex32(st2);
    serial_text(" fnum=");
    serial_hex32(fnum);
    serial_text(" (unverified on real hw)\r\n");
    return true;
}
#endif
