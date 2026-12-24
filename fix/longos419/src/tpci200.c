/* tpci200.c - s150 TEWS TPCI200 IndustryPack
   carrier claim, polled. BAR0 is the local
   config register file (rev id +0x00, slot ctrl
   +0x02.., status +0x0C; rig diag1 dump matched
   the documented local-config pattern, not an
   ID PROM as pre-registered). The IP ID space
   sits in a LAS window: scan BAR2..BAR5 for the
   "IPAC" ID PROM magic (rig seats an ipoctal232
   in slot A). Silent when absent; present but
   magicless is loud, never fatal. Real TEWS
   carrier/IP card unverified, stated. */
#include "tpci200.h"
#ifndef TPCI200_HOST_TEST
#include "pci.h"
#include "serial.h"

bool tpci200_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !tpci200_id_match(dv->vendor, dv->device))
            continue;
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0006u));  /* mem + bus master */
        u16 rev = 0, status = 0;
        if(!dv->bar_is_io[0] && dv->bars[0]){
            volatile u8 *r = (volatile u8 *)(uptr)dv->bars[0];
            rev = *(volatile u16 *)(r + 0x00);
            status = *(volatile u16 *)(r + 0x0C);
        }
        u32 win_bar = 0xFFFFFFFFu, win_off = 0, win_stride = 0;
        u8 idb[8] = {0};
        for(u32 b = 2; b < 6 && win_bar == 0xFFFFFFFFu; b++){
            if(dv->bar_is_io[b] || !dv->bars[b]) continue;
            volatile u8 *r = (volatile u8 *)(uptr)dv->bars[b];
            for(u32 off = 0; off < 0x400 &&
                win_bar == 0xFFFFFFFFu; off++){
                for(u32 st = 1; st <= 2; st++){
                    u8 tmp[8];
                    for(u32 k = 0; k < 8; k++)
                        tmp[k] = r[off + k*st];
                    if(tpci200_id_magic(tmp, 1)){
                        win_bar = b; win_off = off;
                        win_stride = st;
                        for(u32 k = 0; k < 8; k++) idb[k] = tmp[k];
                        break;
                    }
                }
            }
        }
        serial_text("[TPCI200] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" rev=");
        serial_hex32(rev);
        serial_text(" status=");
        serial_hex32(status);
        serial_text(" bar=");
        serial_hex32(win_bar);
        serial_text(" off=");
        serial_hex32(win_off);
        serial_text(" stride=");
        serial_hex32(win_stride);
        serial_text(" manuf=");
        serial_hex32(idb[4]);
        serial_text(" model=");
        serial_hex32(idb[5]);
        serial_text(" rev2=");
        serial_hex32(idb[6]);
        if(win_bar != 0xFFFFFFFFu)
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL no IPAC magic in LAS scan\r\n");
        return win_bar != 0xFFFFFFFFu;
    }
    return false;   /* absent: silent */
}
#endif
