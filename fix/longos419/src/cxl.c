/* cxl.c - s148 CXL Type-3 claim, polled. Diag-prints
   every CXL-vendor / memory-controller function so
   the real topology ids are on record, then claims
   the header-type-0 endpoint: enables memory decode,
   reads BAR0/BAR2 first dwords. HDM decoder and
   memory mapping stay off. Silent when no candidate
   exists; present but unreadable is loud, never
   fatal. */
#include "cxl.h"
#ifndef CXL_HOST_TEST
#include "pci.h"
#include "serial.h"

bool cxl_init(void){
    const pci_device_t *ep = 0;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !cxl_candidate(dv->vendor, dv->device,
                                 dv->class_code, dv->subclass))
            continue;
        serial_text("[CXL] diag id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" class=");
        serial_hex32(dv->class_code);
        serial_text(" sub=");
        serial_hex32(dv->subclass);
        serial_text(" hdr=");
        serial_hex32(dv->header_type);
        serial_text(" bus=");
        serial_hex32(dv->bus);
        serial_text(" bar0=");
        serial_hex64(dv->bars[0]);
        serial_text(" bar2=");
        serial_hex64(dv->bars[2]);
        serial_text("\r\n");
        if(cxl_is_endpoint(dv->header_type) && !ep)
            ep = dv;
    }
    if(!ep) return false;   /* absent: silent */
    if(ep->bar_is_io[0] || !ep->bars[0] ||
       ep->bar_is_io[2] || !ep->bars[2]){
        serial_text("[CXL] FAIL BAR0/BAR2 MMIO missing id=");
        serial_hex32(ep->vendor);
        serial_text(":");
        serial_hex32(ep->device);
        serial_text("\r\n");
        return false;
    }
    u16 cmd = pci_read16(ep->bus, ep->dev, ep->func, 0x04);
    pci_write16(ep->bus, ep->dev, ep->func, 0x04,
                (u16)(cmd | 0x0002u));   /* memory decode */
    volatile u32 *r0 = (volatile u32 *)(uptr)ep->bars[0];
    volatile u32 *r2 = (volatile u32 *)(uptr)ep->bars[2];
    u32 b0 = r0[0], b0_4 = r0[1], b2 = r2[0], b2_4 = r2[1];
    bool ok = cxl_reg_ok(b0) && cxl_reg_ok(b2);
    serial_text("[CXL] id=");
    serial_hex32(ep->vendor);
    serial_text(":");
    serial_hex32(ep->device);
    serial_text(" bar0=");
    serial_hex64(ep->bars[0]);
    serial_text(" r0=");
    serial_hex32(b0);
    serial_text(":");
    serial_hex32(b0_4);
    serial_text(" bar2=");
    serial_hex64(ep->bars[2]);
    serial_text(" r2=");
    serial_hex32(b2);
    serial_text(":");
    serial_hex32(b2_4);
    serial_text(ok ? " PASS (unverified on real hw)\r\n"
                   : " FAIL\r\n");
    return ok;
}
#endif
