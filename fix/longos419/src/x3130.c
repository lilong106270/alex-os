/* x3130.c - s151 TI XIO3130 PCIe switch claim,
   polled. Diag-prints every 104c bridge function
   so real ids are on record; PASS needs upstream
   and downstream both seen. Silent when no
   upstream exists. */
#include "x3130.h"
#ifndef X3130_HOST_TEST
#include "pci.h"
#include "serial.h"

bool x3130_init(void){
    const pci_device_t *up = 0;
    u32 dn = 0;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || dv->vendor != X3130_VENDOR) continue;
        if(!x3130_class_ok(dv->class_code, dv->subclass))
            continue;
        serial_text("[X3130] diag id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" bus=");
        serial_hex32(dv->bus);
        serial_text(" dev=");
        serial_hex32(dv->dev);
        serial_text(" secbus=");
        serial_hex32(pci_read8(dv->bus, dv->dev, dv->func, 0x19));
        serial_text("\r\n");
        if(x3130_up_match(dv->vendor, dv->device) && !up) up = dv;
        if(x3130_dn_match(dv->vendor, dv->device)) dn++;
    }
    if(!up) return false;   /* absent: silent */
    serial_text("[X3130] up=");
    serial_hex32(up->device);
    serial_text(" dncount=");
    serial_hex32(dn);
    serial_text(" secbus=");
    serial_hex32(pci_read8(up->bus, up->dev, up->func, 0x19));
    if(dn >= 1)
        serial_text(" PASS (unverified on real hw)\r\n");
    else
        serial_text(" FAIL no-downstream (unverified on real hw)\r\n");
    return true;
}
#endif
