/* lpt2.c - s160 ISA parallel LPT2 (SPP 0x278),
   polled. Selftest: status present, data and
   control write/read back, strobe the probe
   message out. Silent when status floats 0xFF
   (no LPT2 decoded); failures loud, never fatal. */
#include "lpt2.h"
#ifndef LPT2_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static void io_delay(void){ outb(0x80, 0); }

bool lpt2_init(void){
    u8 status = inb(LPT2_BASE + LPT2_REG_STATUS);
    if(!lpt2_status_present(status))
        return false;   /* absent: silent */
    outb(LPT2_BASE + LPT2_REG_CONTROL, LPT2_CTL_IDLE);
    io_delay();
    u8 ctl = inb(LPT2_BASE + LPT2_REG_CONTROL);
    outb(LPT2_BASE + LPT2_REG_DATA, LPT2_PROBE_BYTE);
    io_delay();
    u8 data = inb(LPT2_BASE + LPT2_REG_DATA);
    const char *msg = LPT2_MSG;
    for(u32 i = 0; i < LPT2_MSG_LEN; i++){
        outb(LPT2_BASE + LPT2_REG_DATA, (u8)msg[i]);
        io_delay();
        outb(LPT2_BASE + LPT2_REG_CONTROL,
             LPT2_CTL_STROBED);
        io_delay();
        outb(LPT2_BASE + LPT2_REG_CONTROL, LPT2_CTL_IDLE);
        io_delay();
    }
    u8 status2 = inb(LPT2_BASE + LPT2_REG_STATUS);
    bool ok = lpt2_status_ready(status) &&
              data == LPT2_PROBE_BYTE &&
              lpt2_control_matches(LPT2_CTL_IDLE, ctl);
    serial_text("[LPT2] base=");
    serial_hex32(LPT2_BASE);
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
