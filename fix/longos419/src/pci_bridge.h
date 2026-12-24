#ifndef LONGOS_PCI_BRIDGE_H
#define LONGOS_PCI_BRIDGE_H
#include "types.h"

/* s153 QEMU pci-bridge standard PCI bridge: PCI bridge
   1B36u:0001u, class 06/04, header type 1
   (scouted 2026-12-24 info pci).
   Claim only; hotplug/power stay off. */
#define PCI_BRIDGE_VENDOR 0x1B36u
#define PCI_BRIDGE_DEVICE 0x0001u

static inline bool pci_bridge_id_match(u16 vendor, u16 device){
    return vendor == PCI_BRIDGE_VENDOR &&
           device == PCI_BRIDGE_DEVICE;
}
static inline bool pci_bridge_class_ok(u8 class_code, u8 subclass,
                                   u8 header_type){
    return class_code == 0x06u && subclass == 0x04u &&
           (header_type & 0x7Fu) == 1u;
}
static inline bool pci_bridge_link_ok(u8 secbus){
    return secbus != 0u;
}
bool pci_bridge_init(void);
#endif
