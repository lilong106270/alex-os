/* lpt3.c - s161 ISA parallel LPT3 (SPP 0x3BC),
   polled. Selftest: status present, data and
   control write/read back, strobe the probe
   message out. Silent when status floats 0xFF
   (no LPT3 decoded); failures loud, never fatal. */
#include "lpt3.h"
#ifndef LPT3_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static void io_delay(void){ outb(0x80, 0); }

bool lpt3_init(void){
    u8 status = inb(LPT3_BASE + LPT3_REG_STATUS);
    if(!lpt3_status_present(status))
        return false;   /* absent: silent */
    outb(LPT3_BASE + LPT3_REG_CONTROL, LPT3_CTL_IDLE);
    io_delay();
    u8 ctl = inb(LPT3_BASE + LPT3_REG_CONTROL);
    outb(LPT3_BASE + LPT3_REG_DATA, LPT3_PROBE_BYTE);
    io_delay();
    u8 data = inb(LPT3_BASE + LPT3_REG_DATA);
    const char *msg = LPT3_MSG;
    for(u32 i = 0; i < LPT3_MSG_LEN; i++){
        outb(LPT3_BASE + LPT3_REG_DATA, (u8)msg[i]);
        io_delay();
        outb(LPT3_BASE + LPT3_REG_CONTROL,
             LPT3_CTL_STROBED);
        io_delay();
        outb(LPT3_BASE + LPT3_REG_CONTROL, LPT3_CTL_IDLE);
        io_delay();
    }
    u8 status2 = inb(LPT3_BASE + LPT3_REG_STATUS);
    bool ok = lpt3_status_ready(status) &&
              data == LPT3_PROBE_BYTE &&
              lpt3_control_matches(LPT3_CTL_IDLE, ctl);
    serial_text("[LPT3] base=");
    serial_hex32(LPT3_BASE);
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
