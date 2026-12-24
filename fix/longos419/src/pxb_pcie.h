#ifndef LONGOS_PXB_PCIE_H
#define LONGOS_PXB_PCIE_H
#include "types.h"

/* s151 QEMU pxb-pcie: PCIe expander host bridge
   1b36:000b, class 06/00, header type 0 (scouted
   2026-12-24 info pci). Claim only; NUMA/hotplug
   stay off. */
#define PXB_PCIE_VENDOR 0x1B36u
#define PXB_PCIE_DEVICE 0x000Bu

static inline bool pxb_pcie_id_match(u16 vendor, u16 device){
    return vendor == PXB_PCIE_VENDOR &&
           device == PXB_PCIE_DEVICE;
}
static inline bool pxb_pcie_class_ok(u8 class_code, u8 subclass,
                                     u8 header_type){
    return class_code == 0x06u && subclass == 0x00u &&
           (header_type & 0x7Fu) == 0u;
}
bool pxb_pcie_init(void);
#endif
