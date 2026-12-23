/* applesmc.c - s142 Apple SMC key read, polled.
   Selftest: "OSK0" prefix and "REV " revision. Status
   port values are traced and printed; the QEMU model
   is synchronous, so waits are bounded polls that
   proceed on timeout rather than hang. Silent when
   the status port reads 0xFF; other failures are
   loud, never fatal. */
#include "applesmc.h"
#ifndef APPLESMC_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static void io_delay(void){ outb(0x80, 0); }

/* Bounded wait for the status byte to change from the
   value seen before a write; returns the last status
   either way (the trace is evidence, not a gate). */
static u8 smc_wait_change(u8 before){
    u8 st = before;
    for(u32 i = 0; i < 100000; i++){
        st = inb(APPLESMC_CMD_PORT);
        if(st != before) break;
        __asm__ volatile("pause");
    }
    return st;
}

static u8 smc_trace[8];
static u32 smc_trace_n;

/* Read one key into buf (len bytes). Returns false if
   the status port goes 0xFF mid-transaction. */
static bool smc_read_key(const char *key, u8 len, u8 *buf){
    u8 st = inb(APPLESMC_CMD_PORT);
    outb(APPLESMC_CMD_PORT, APPLESMC_CMD_READ);
    st = smc_wait_change(st);
    if(smc_trace_n < 8) smc_trace[smc_trace_n++] = st;
    for(u32 i = 0; i < APPLESMC_KEY_LEN; i++){
        outb(APPLESMC_DATA_PORT, (u8)key[i]);
        io_delay();
        st = inb(APPLESMC_CMD_PORT);
        if(st == 0xFFu) return false;
    }
    outb(APPLESMC_DATA_PORT, len);
    io_delay();
    st = inb(APPLESMC_CMD_PORT);
    if(smc_trace_n < 8) smc_trace[smc_trace_n++] = st;
    if(st == 0xFFu) return false;
    for(u32 i = 0; i < len; i++){
        buf[i] = inb(APPLESMC_DATA_PORT);
        io_delay();
    }
    return true;
}

bool applesmc_init(void){
    u8 status = inb(APPLESMC_CMD_PORT);
    if(!applesmc_status_present(status))
        return false;   /* absent: silent */
    u8 osk[APPLESMC_OSK_LEN];
    for(u32 i = 0; i < APPLESMC_OSK_LEN; i++) osk[i] = 0;
    /* QEMU model has no "#KEY" key (rig2/rig3: status
       after the length byte is 0x00 for "#KEY" vs 0x05
       data-ready for OSK0/REV, and the data reads back
       stale bytes); a real SMC does. PASS therefore
       rests on OSK0 prefix + REV, values printed. */
    u8 rev[6];
    bool r2 = smc_read_key("OSK0", APPLESMC_OSK_LEN, osk);
    bool r4 = smc_read_key("REV ", 6, rev);
    bool ok = r2 && r4 && applesmc_osk_prefix_ok(osk) &&
              (rev[0] | rev[1] | rev[2]) != 0;
    serial_text("[APPLESMC] status=");
    serial_hex32(status);
    serial_text(" trace=");
    for(u32 i = 0; i < smc_trace_n; i++){
        if(i) serial_text(":");
        serial_hex32(smc_trace[i]);
    }
    serial_text(" rev=");
    serial_hex32(((u32)rev[0] << 24) | ((u32)rev[1] << 16) |
                 ((u32)rev[2] << 8) | (u32)rev[3]);
    serial_hex32(((u32)rev[4] << 8) | (u32)rev[5]);
    serial_text(" osk0=");
    serial_hex32(((u32)osk[0] << 24) | ((u32)osk[1] << 16) |
                 ((u32)osk[2] << 8) | (u32)osk[3]);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
