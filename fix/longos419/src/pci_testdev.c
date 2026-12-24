/* pci_testdev.c - s150 QEMU pci-testdev claim,
   polled. Runs test 0 on the BAR0 memory header:
   write test number, read width/offset/data,
   write data back at offset, verify count and
   the 0xFA match mark. Silent when absent;
   present but failing is loud, never fatal. */
#include "pci_testdev.h"
#ifndef PCI_TESTDEV_HOST_TEST
#include "pci.h"
#include "serial.h"

bool pci_testdev_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pci_testdev_id_match(dv->vendor, dv->device))
            continue;
        u64 bar = 0;
        for(u32 b = 0; b < 6; b++){
            if(!dv->bar_is_io[b] && dv->bars[b]){
                bar = dv->bars[b]; break;
            }
        }
        if(!bar){
            serial_text("[PCI-TESTDEV] FAIL no MMIO BAR\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0006u));  /* mem + bus master */
        volatile u8 *r = (volatile u8 *)(uptr)bar;
        r[PCI_TESTDEV_HDR_TEST] = 0;   /* start test 0 */
        u8 width = r[PCI_TESTDEV_HDR_WIDTH];
        u32 off = *(volatile u32 *)(r + PCI_TESTDEV_HDR_OFFSET);
        u8 data = r[PCI_TESTDEV_HDR_DATA];
        char name[24];
        for(u32 k = 0; k < 23; k++){
            name[k] = (char)r[PCI_TESTDEV_HDR_NAME + k];
            if(!name[k]) break;
            name[23] = 0;
        }
        name[23] = 0;
        bool hdr_ok = pci_testdev_width_ok(width) &&
                      pci_testdev_offset_ok(off);
        if(hdr_ok){
            if(width == 1) r[off] = data;
            else if(width == 2)
                *(volatile u16 *)(r + off) = data;
            else
                *(volatile u32 *)(r + off) = data;
        }
        u32 count = *(volatile u32 *)(r + PCI_TESTDEV_HDR_COUNT);
        u8 mark = r[PCI_TESTDEV_HDR_DATA];
        bool ok = hdr_ok && count >= 1 &&
                  mark == PCI_TESTDEV_DATAMATCH;
        serial_text("[PCI-TESTDEV] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" width=");
        serial_hex32(width);
        serial_text(" off=");
        serial_hex32(off);
        serial_text(" data=");
        serial_hex32(data);
        serial_text(" count=");
        serial_hex32(count);
        serial_text(" mark=");
        serial_hex32(mark);
        serial_text(" name=");
        serial_text(name);
        if(ok)
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL\r\n");
        return ok;
    }
    return false;   /* absent: silent */
}
#endif
