/* pcie_rp.c - s149 PCIe root port claim, polled.
   Diag-prints every PCI-to-PCI bridge function so
   the real topology ids are on record, then claims
   the first with a PCIe capability whose port type
   is root port: reads secondary bus and link
   status. Hotplug/power management stay off.
   Silent when no candidate exists; present but
   capless is loud, never fatal. */
#include "pcie_rp.h"
#ifndef PCIE_RP_HOST_TEST
#include "pci.h"
#include "serial.h"

bool pcie_rp_init(void){
    const pci_device_t *ep = 0;
    u8 ep_cap = 0;
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !pcie_rp_candidate(dv->class_code,
                                     dv->subclass,
                                     dv->header_type))
            continue;
        /* Walk the capability chain for PCIe cap. */
        u8 cap = pci_read8(dv->bus, dv->dev, dv->func, 0x34);
        u8 pcie_cap = 0;
        for(u32 guard = 0; guard < 48 && cap; guard++){
            if(!pcie_rp_cap_off_ok(cap)) break;
            u8 id = pci_read8(dv->bus, dv->dev, dv->func, cap);
            if(id == PCIE_CAP_ID){ pcie_cap = cap; break; }
            cap = pci_read8(dv->bus, dv->dev, dv->func,
                            (u8)(cap + 1));
        }
        u16 flags = pcie_cap ?
            pci_read16(dv->bus, dv->dev, dv->func,
                       (u8)(pcie_cap + 2)) : 0;
        serial_text("[PCIE-RP] diag id=");
        serial_hex32(dv->vendor);
        serial_text(":");
        serial_hex32(dv->device);
        serial_text(" bus=");
        serial_hex32(dv->bus);
        serial_text(" dev=");
        serial_hex32(dv->dev);
        serial_text(" cap=");
        serial_hex32(pcie_cap);
        serial_text(" flags=");
        serial_hex32(flags);
        serial_text("\r\n");
        if(pcie_cap && pcie_rp_is_root_port(flags) && !ep){
            ep = dv;
            ep_cap = pcie_cap;
        }
    }
    if(!ep) return false;   /* absent: silent */
    u8 sec = pci_read8(ep->bus, ep->dev, ep->func, 0x19);
    u16 link = pci_read16(ep->bus, ep->dev, ep->func,
                          (u8)(ep_cap + 0x12));
    serial_text("[PCIE-RP] id=");
    serial_hex32(ep->vendor);
    serial_text(":");
    serial_hex32(ep->device);
    serial_text(" secbus=");
    serial_hex32(sec);
    serial_text(" link=");
    serial_hex32(link);
    serial_text(" speed=");
    serial_hex32(pcie_rp_link_speed(link));
    serial_text(" width=");
    serial_hex32(pcie_rp_link_width(link));
    serial_text(" PASS (unverified on real hw)\r\n");
    return true;
}
#endif
