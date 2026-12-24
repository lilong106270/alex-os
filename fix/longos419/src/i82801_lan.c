/* i82801_lan.c - s155 ICH2 integrated LAN claim,
   polled. Silent when absent; present but
   unexpected class/IO BAR is loud, never fatal. */
#include "i82801_lan.h"
#ifndef I82801_LAN_HOST_TEST
#include "pci.h"
#include "serial.h"

static u16 inw(u16 p){ u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }

bool i82801_lan_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !i82801_lan_id_match(dv->vendor, dv->device))
            continue;
        u32 io = 0;
        for(u32 b = 0; b < 6; b++)
            if(i82801_lan_iobar_ok(dv->bar_is_io[b], dv->bars[b])){
                io = (u32)dv->bars[b]; break;
            }
        u32 scb = io ? inw((u16)io) : 0xFFFFu;
        serial_text("[I82801-LAN] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" class=");
        serial_hex32(((u32)dv->class_code << 8) | dv->subclass);
        serial_text(" io=");
        serial_hex32(io);
        serial_text(" scb=");
        serial_hex32(scb);
        if(i82801_lan_class_ok(dv->class_code, dv->subclass) && io)
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL class/io (unverified on real hw)\r\n");
        return true;
    }
    return false;   /* absent: silent */
}
#endif
