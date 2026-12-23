/* lpt.c - s142 ISA parallel port (SPP), polled.
   Selftest: status present, data register write/read
   back, control write/read back, then strobe the
   probe message out byte by byte. Silent when the
   status port reads 0xFF (no LPT decoded); other
   failures are loud, never fatal. */
#include "lpt.h"
#ifndef LPT_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static void io_delay(void){ outb(0x80, 0); }

bool lpt_init(void){
    u8 status = inb(LPT_BASE + LPT_REG_STATUS);
    if(!lpt_status_present(status))
        return false;   /* absent: silent */
    outb(LPT_BASE + LPT_REG_CONTROL, LPT_CTL_IDLE);
    io_delay();
    u8 ctl = inb(LPT_BASE + LPT_REG_CONTROL);
    outb(LPT_BASE + LPT_REG_DATA, LPT_PROBE_BYTE);
    io_delay();
    u8 data = inb(LPT_BASE + LPT_REG_DATA);
    const char *msg = LPT_MSG;
    for(u32 i = 0; i < LPT_MSG_LEN; i++){
        outb(LPT_BASE + LPT_REG_DATA, (u8)msg[i]);
        io_delay();
        outb(LPT_BASE + LPT_REG_CONTROL, LPT_CTL_STROBED);
        io_delay();
        outb(LPT_BASE + LPT_REG_CONTROL, LPT_CTL_IDLE);
        io_delay();
    }
    u8 status2 = inb(LPT_BASE + LPT_REG_STATUS);
    bool ok = lpt_status_ready(status) &&
              data == LPT_PROBE_BYTE &&
              lpt_control_matches(LPT_CTL_IDLE, ctl);
    serial_text("[LPT] base=");
    serial_hex32(LPT_BASE);
    serial_text(" status=");
    serial_hex32(status);
    serial_text(":");
    serial_hex32(status2);
    serial_text(" ctl=");
    serial_hex32(ctl);
    serial_text(" data=");
    serial_hex32(data);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
