/* pxb_pcie.c - s151 pxb-pcie host bridge claim,
   polled. Silent when 1b36:000b absent; present
   but unexpected class is loud, never fatal. */
#include "pxb_pcie.h"
#ifndef PXB_PCIE_HOST_TEST
#include "pci.h"
#include "serial.h"

bool pxb_pcie_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pxb_pcie_id_match(dv->vendor, dv->device))
            continue;
        serial_text("[PXB-PCIE] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" bus=");
        serial_hex32(dv->bus);
        serial_text(" dev=");
        serial_hex32(dv->dev);
        serial_text(" class=");
        serial_hex32(((u32)dv->class_code << 8) | dv->subclass);
        serial_text(" hdr=");
        serial_hex32(dv->header_type);
        if(pxb_pcie_class_ok(dv->class_code, dv->subclass,
                             dv->header_type))
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL class (unverified on real hw)\r\n");
        return true;
    }
    return false;   /* absent: silent */
}
#endif
