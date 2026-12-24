/* pcie_pci_br.c - s153 pcie_pci_br bridge claim, polled.
   Silent when absent; present but unexpected
   class/link is loud, never fatal. */
#include "pcie_pci_br.h"
#ifndef PCIE_PCI_BR_HOST_TEST
#include "pci.h"
#include "serial.h"

bool pcie_pci_br_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pcie_pci_br_id_match(dv->vendor, dv->device))
            continue;
        u8 secbus = pci_read8(dv->bus, dv->dev, dv->func, 0x19);
        u8 subbus = pci_read8(dv->bus, dv->dev, dv->func, 0x1A);
        serial_text("[PCIE-PCI-BR] id=");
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
        serial_text(" secbus=");
        serial_hex32(secbus);
        serial_text(" subbus=");
        serial_hex32(subbus);
        serial_text(" bar0=");
        serial_hex32((u32)dv->bars[0]);
        if(pcie_pci_br_class_ok(dv->class_code, dv->subclass,
                           dv->header_type) &&
           pcie_pci_br_link_ok(secbus))
            serial_text(" PASS (unverified on real hw)\r\n");
        else
            serial_text(" FAIL class/link (unverified on real hw)\r\n");
        return true;
    }
    return false;   /* absent: silent */
}
#endif
