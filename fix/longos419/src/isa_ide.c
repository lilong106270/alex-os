/* isa_ide.c - s155 ISA IDE IDENTIFY claim,
   polled. Silent when the channel floats;
   present but IDENTIFY fails is loud. */
#include "isa_ide.h"
#ifndef ISA_IDE_HOST_TEST
#include "serial.h"

static u8 inb(u16 p){ u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void outb(u16 p, u8 v){ __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }

bool isa_ide_init(void){
    u8 status = inb(ISA_IDE_STATUS);
    if(!isa_ide_status_present(status))
        return false;   /* absent: silent */
    outb(ISA_IDE_BASE + 6, 0xA0);   /* master, LBA off */
    for(u32 i = 0; i < 100000; i++)
        if(!(inb(ISA_IDE_STATUS) & 0x80u)) break;
    outb(ISA_IDE_STATUS, ISA_IDE_CMD_IDENTIFY);
    u8 st = 0;
    for(u32 i = 0; i < 1000000; i++){
        st = inb(ISA_IDE_STATUS);
        if(isa_ide_drq(st) || (st & 0x01u)) break;
    }
    u16 model0 = 0;
    if(isa_ide_drq(st)){
        for(u32 w = 0; w < 256; w++){
            u16 v = inw(ISA_IDE_BASE);
            if(w == 27) model0 = v;
        }
    }
    serial_text("[ISA-IDE] status=");
    serial_hex32(status);
    serial_text(" st=");
    serial_hex32(st);
    serial_text(" model0=");
    serial_hex32(model0);
    if(isa_ide_drq(st) && isa_ide_model_ok(model0))
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL identify (unverified on real hw)\r\n");
    return true;
}
#endif
