/* pxb_cxl.c - s161 pxb-cxl host bridge claim,
   polled. Silent when no 1b36:000b host bridge or
   no downstream cxl-rp (the pxb-pcie-only topology
   stays silent here); present CXL topology but
   unexpected class is loud, never fatal. */
#include "pxb_cxl.h"
#ifndef PXB_CXL_HOST_TEST
#include "pci.h"
#include "serial.h"

bool pxb_cxl_init(void){
    const pci_device_t *hb = 0;
    u8 rp_bus = 0;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv) continue;
        if(!hb && pxb_cxl_id_match(dv->vendor, dv->device))
            hb = dv;
        if(!rp_bus && pxb_cxl_rp_match(dv->vendor,
                        dv->device, dv->bus))
            rp_bus = dv->bus;
    }
    if(!hb || !rp_bus)
        return false;   /* absent: silent */
    bool ok = pxb_cxl_face_ok(
        pxb_cxl_class_ok(hb->class_code, hb->subclass,
                         hb->header_type),
        rp_bus != 0);
    serial_text("[PXB-CXL] id=");
    serial_hex32(hb->vendor);
    serial_text(":");
    serial_hex32(hb->device);
    serial_text(" class=");
    serial_hex32(((u32)hb->class_code << 8) | hb->subclass);
    serial_text(" rpbus=");
    serial_hex32(rp_bus);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL class (unverified on real hw)\r\n");
    return ok;
}
#endif
