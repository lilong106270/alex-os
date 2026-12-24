#ifndef LONGOS_PCIE_PCI_BR_H
#define LONGOS_PCIE_PCI_BR_H
#include "types.h"

/* s153 QEMU pcie-pci-bridge PCIe-to-PCI bridge: PCI bridge
   1B36u:000Eu, class 06/04, header type 1
   (scouted 2026-12-24 info pci).
   Claim only; hotplug/power stay off. */
#define PCIE_PCI_BR_VENDOR 0x1B36u
#define PCIE_PCI_BR_DEVICE 0x000Eu

static inline bool pcie_pci_br_id_match(u16 vendor, u16 device){
    return vendor == PCIE_PCI_BR_VENDOR &&
           device == PCIE_PCI_BR_DEVICE;
}
static inline bool pcie_pci_br_class_ok(u8 class_code, u8 subclass,
                                   u8 header_type){
    return class_code == 0x06u && subclass == 0x04u &&
           (header_type & 0x7Fu) == 1u;
}
static inline bool pcie_pci_br_link_ok(u8 secbus){
    return secbus != 0u;
}
bool pcie_pci_br_init(void);
#endif
