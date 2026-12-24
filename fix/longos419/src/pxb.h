#ifndef LONGOS_PXB_H
#define LONGOS_PXB_H
#include "types.h"

/* s156 QEMU pxb: PCI expander host bridge 1b36:0009,
   class 06/00, header type 0, on i440fx only (q35
   refuses: pxb cannot reside on a PCIe bus). The
   downstream PCI bridge presents 1b36:0001 on the
   expander bus; its secondary bus number (config
   0x19, header type 1) is the link evidence. Claim
   only; NUMA/hotplug stay off. pxb-pcie (1b36:000b)
   was claimed in s151. */
#define PXB_VENDOR 0x1B36u
#define PXB_DEVICE 0x0009u
#define PXB_BRIDGE_DEVICE 0x0001u
#define PXB_CFG_SECBUS 0x19u

static inline bool pxb_id_match(u16 vendor, u16 device){
    return vendor == PXB_VENDOR && device == PXB_DEVICE;
}
static inline bool pxb_class_ok(u8 class_code, u8 subclass,
                                u8 header_type){
    return class_code == 0x06u && subclass == 0x00u &&
           (header_type & 0x7Fu) == 0u;
}
static inline bool pxb_bridge_id_match(u16 vendor, u16 device,
                                       u8 header_type){
    return vendor == PXB_VENDOR &&
           device == PXB_BRIDGE_DEVICE &&
           (header_type & 0x7Fu) == 1u;
}
static inline bool pxb_secbus_ok(u8 secbus){
    return secbus != 0u;
}
bool pxb_init(void);
#endif
