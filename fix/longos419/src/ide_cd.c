/* ide_cd.c - s158 ATAPI CD-ROM IDENTIFY PACKET
   claim, polled, master then slave. Silent when
   the channel floats or the signature is not
   ATAPI; a signed CD whose IDENTIFY PACKET fails
   is loud, never fatal. */
#include "ide_cd.h"
#ifndef IDE_CD_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }

static bool ide_cd_probe(u32 unit){
    outb(IDE_CD_BASE + 6, unit ? 0xB0 : 0xA0);
    for(u32 i = 0; i < 100000; i++)
        if(!(inb(IDE_CD_STATUS) & 0x80u)) break;
    u8 mid = inb(IDE_CD_BASE + 4);
    u8 high = inb(IDE_CD_BASE + 5);
    if(!ide_cd_sig_ok(mid, high))
        return false;   /* disk/CF/absent: silent */
    outb(IDE_CD_STATUS, IDE_CD_CMD_IDENTIFY_PACKET);
    u8 st = 0;
    for(u32 i = 0; i < 1000000; i++){
        st = inb(IDE_CD_STATUS);
        if(ide_cd_drq(st) || (st & 0x01u)) break;
    }
    serial_text("[IDE-CD] unit=");
    serial_hex32(unit);
    serial_text(" sig=");
    serial_hex32(((u32)high << 8) | mid);
    if(!ide_cd_drq(st)){
        serial_text(" FAIL drq (unverified on real hw)\r\n");
        return true;
    }
    u16 word0 = 0, model0 = 0;
    for(u32 w = 0; w < 256; w++){
        u16 v = inw(IDE_CD_BASE);
        if(w == 0) word0 = v;
        if(w == 27) model0 = v;
    }
    serial_text(" word0=");
    serial_hex32(word0);
    serial_text(" model0=");
    serial_hex32(model0);
    if(ide_cd_word0_ok(word0) && ide_cd_model_ok(model0))
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL word0/model (unverified on real hw)\r\n");
    return true;
}

bool ide_cd_init(void){
    if(!ide_cd_status_present(inb(IDE_CD_STATUS)))
        return false;   /* absent: silent */
    if(ide_cd_probe(0)) return true;
    return ide_cd_probe(1);
}
#endif
