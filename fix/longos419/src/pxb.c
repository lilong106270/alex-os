/* pxb.c - s156 pxb host bridge claim, polled.
   Silent when 1b36:0009 absent; present but
   unexpected class/secbus is loud, never fatal. */
#include "pxb.h"
#ifndef PXB_HOST_TEST
#include "pci.h"
#include "serial.h"

bool pxb_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pxb_id_match(dv->vendor, dv->device))
            continue;
        u32 secbus = 0;
        for(u32 j = 0; j < pci_count(); j++){
            const pci_device_t *br = pci_device(j);
            if(!br || !pxb_bridge_id_match(br->vendor,
                        br->device, br->header_type))
                continue;
            u8 sb = pci_read8(br->bus, br->dev, br->func,
                              PXB_CFG_SECBUS);
            if(pxb_secbus_ok(sb)){ secbus = sb; break; }
        }
        serial_text("[PXB] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" class=");
        serial_hex32(((u32)dv->class_code << 8) | dv->subclass);
        serial_text(" secbus=");
        serial_hex32(secbus);
        if(pxb_class_ok(dv->class_code, dv->subclass,
                        dv->header_type) &&
           pxb_secbus_ok((u8)secbus))
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL class/secbus (unverified on real hw)\r\n");
        return true;
    }
    return false;   /* absent: silent */
}
#endif
