/* ctucan.c - s143 CTU CAN FD PCI card, polled claim.
   Reads the bridge ID (core count) and each core's
   DEVICE_ID/version; no frames sent, cores left as
   found. Silent when absent; present but failing is
   loud with a register dump, never fatal. */
#include "ctucan.h"
#ifndef CTUCAN_HOST_TEST
#include "pci.h"
#include "serial.h"

bool ctucan_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !ctucan_id_match(dv->vendor, dv->device))
            continue;
        if(dv->bar_is_io[0] || dv->bar_is_io[1] ||
           !dv->bars[0] || !dv->bars[1]){
            serial_text("[CTUCAN] FAIL bars\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0002u));   /* MEM space on */
        volatile u32 *bridge =
            (volatile u32 *)(uptr)(dv->bars[0] & ~0xFull);
        volatile u32 *cores =
            (volatile u32 *)(uptr)(dv->bars[1] & ~0xFull);
        u32 bridge_id = bridge[0];
        u32 ncores = ctucan_bridge_cores(bridge_id);
        u32 id0 = cores[CTUCAN_REG_DEVICE_ID / 4];
        /* Second core window offset is not assumed:
           scan BAR1 page offsets for another DEVICE_ID
           (rig diag1: +0x8000 reads 0). */
        u32 id1 = 0, core1_off = 0;
        for(u32 off = 0x1000; off < 0x10000; off += 0x1000){
            u32 v = cores[off / 4];
            if(ctucan_device_id_ok(v)){
                id1 = v; core1_off = off; break;
            }
        }
        bool ok = ncores >= 1 && ctucan_device_id_ok(id0) &&
                  (ncores < 2 || core1_off != 0);
        serial_text("[CTUCAN] bridge=");
        serial_hex32(bridge_id);
        serial_text(" cores=");
        serial_hex32(ncores);
        serial_text(" id0=");
        serial_hex32(id0);
        serial_text(" id1=");
        serial_hex32(id1);
        serial_text(" core1_off=");
        serial_hex32(core1_off);
        serial_text(" ver=");
        serial_hex32(ctucan_version_major(id0));
        serial_text(".");
        serial_hex32(ctucan_version_minor(id0));
        serial_text(ok ? " PASS (unverified on real hw)\r\n"
                       : " FAIL\r\n");
        if(!ok){
            for(u32 k = 0; k < 16; k++){
                serial_text("[CTUCAN] dump core0+");
                serial_hex32(k * 4);
                serial_text("=");
                serial_hex32(cores[k]);
                serial_text("\r\n");
            }
        }
        return ok;
    }
    return false;   /* absent: silent */
}
#endif
