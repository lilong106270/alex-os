/* cxl_cci.c - s154 CXL switch mailbox CCI claim, polled.
   Silent when absent; present but unexpected
   class is loud, never fatal. */
#include "cxl_cci.h"
#ifndef CXL_CCI_HOST_TEST
#include "pci.h"
#include "serial.h"

bool cxl_cci_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !cxl_cci_id_match(dv->vendor, dv->device))
            continue;
        serial_text("[CXL-CCI] id=");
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
        serial_text(" bar0=");
        serial_hex32((u32)dv->bars[0]);
        serial_text(" bar2=");
        serial_hex32((u32)dv->bars[2]);
        if(cxl_cci_class_ok(dv->class_code, dv->subclass))
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL class (unverified on real hw)\r\n");
        return true;
    }
    return false;   /* absent: silent */
}
#endif
