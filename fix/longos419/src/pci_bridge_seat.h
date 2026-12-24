#ifndef LONGOS_PCI_BRIDGE_SEAT_H
#define LONGOS_PCI_BRIDGE_SEAT_H
#include "types.h"

/* s154 QEMU pci-bridge-seat multiseat PCI bridge:
   1B36u:000Au, class 06/04, header type 1
   (scouted 2026-12-24 info pci).
   Claim only; hotplug/power stay off. */
#define PCI_BRIDGE_SEAT_VENDOR 0x1B36u
#define PCI_BRIDGE_SEAT_DEVICE 0x000Au

static inline bool pci_bridge_seat_id_match(u16 vendor, u16 device){
    return vendor == PCI_BRIDGE_SEAT_VENDOR &&
           device == PCI_BRIDGE_SEAT_DEVICE;
}
static inline bool pci_bridge_seat_class_ok(u8 class_code, u8 subclass,
                                   u8 header_type){
    return class_code == 0x06u && subclass == 0x04u &&
           (header_type & 0x7Fu) == 1u;
}
static inline bool pci_bridge_seat_link_ok(u8 secbus){
    return secbus != 0u;
}
bool pci_bridge_seat_init(void);
#endif
