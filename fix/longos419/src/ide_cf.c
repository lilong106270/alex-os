/* ide_cf.c - s157 CompactFlash IDENTIFY claim,
   polled. Silent when the channel floats or the
   IDENTIFY signature is not CF; a CF card whose
   IDENTIFY fails is loud, never fatal. */
#include "ide_cf.h"
#ifndef IDE_CF_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }

bool ide_cf_init(void){
    u8 status = inb(IDE_CF_STATUS);
    if(!ide_cf_status_present(status))
        return false;   /* absent: silent */
    outb(IDE_CF_BASE + 6, 0xA0);   /* master, LBA off */
    for(u32 i = 0; i < 100000; i++)
        if(!(inb(IDE_CF_STATUS) & 0x80u)) break;
    outb(IDE_CF_STATUS, IDE_CF_CMD_IDENTIFY);
    u8 st = 0;
    for(u32 i = 0; i < 1000000; i++){
        st = inb(IDE_CF_STATUS);
        if(ide_cf_drq(st) || (st & 0x01u)) break;
    }
    if(!ide_cf_drq(st))
        return false;   /* no IDENTIFY data: not CF, silent */
    u16 sig = 0, model0 = 0;
    for(u32 w = 0; w < 256; w++){
        u16 v = inw(IDE_CF_BASE);
        if(w == 0) sig = v;
        if(w == 27) model0 = v;
    }
    if(!ide_cf_sig_ok(sig))
        return false;   /* plain disk: silent */
    serial_text("[IDE-CF] sig=");
    serial_hex32(sig);
    serial_text(" model0=");
    serial_hex32(model0);
    if(ide_cf_model_ok(model0))
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL model (unverified on real hw)\r\n");
    return true;
}
#endif
