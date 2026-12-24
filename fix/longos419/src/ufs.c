/* ufs.c - s145 UFSHCI claim, polled. Finds the UFS
   PCI function (id or class), enables MMIO decode,
   reads CAP/VER, sets HCE and reports HCS. No UIC
   commands or transfers yet. Silent when absent;
   present but failing is loud. */
#include "ufs.h"
#ifndef UFS_HOST_TEST
#include "pci.h"
#include "serial.h"

bool ufs_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !ufs_id_match(dv->vendor, dv->device,
                                dv->class_code, dv->subclass))
            continue;
        u64 bar = 0;
        for(u32 b = 0; b < 6; b++){
            if(!dv->bar_is_io[b] && dv->bars[b]){ bar = dv->bars[b]; break; }
        }
        if(!bar){
            serial_text("[UFS] FAIL no MMIO BAR id=");
            serial_hex32(dv->vendor);
            serial_text(":");
            serial_hex32(dv->device);
            serial_text("\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04,
                    (u16)(cmd | 0x0002u));   /* memory space on */
        volatile u8 *r = (volatile u8 *)(uptr)bar;
        u32 cap = *(volatile u32 *)(r + UFS_REG_CAP);
        u32 ver = *(volatile u32 *)(r + UFS_REG_VER);
        u32 hcpid = *(volatile u32 *)(r + UFS_REG_HCPID);
        *(volatile u32 *)(r + UFS_REG_HCE) = 1u;   /* enable */
        u32 hcs = 0;
        for(u32 t = 0; t < 100000u; t++){
            hcs = *(volatile u32 *)(r + UFS_REG_HCS);
            if(hcs & UFS_HCS_UCRDY) break;
        }
        bool ok = ufs_ver_ok(ver) && cap != 0;
        serial_text("[UFS] id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" cap=");
        serial_hex32(cap);
        serial_text(" ver=");
        serial_hex32(ver);
        serial_text(" hcpid=");
        serial_hex32(hcpid);
        serial_text(" hcs=");
        serial_hex32(hcs);
        serial_text(ok ? " PASS (unverified on real hw)\r\n"
                       : " FAIL\r\n");
        return ok;
    }
    return false;   /* absent: silent */
}
#endif
