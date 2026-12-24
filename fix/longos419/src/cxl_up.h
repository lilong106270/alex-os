#ifndef LONGOS_CXL_UP_H
#define LONGOS_CXL_UP_H
#include "types.h"

/* s152 QEMU cxl-upstream switch upstream port: PCI bridge
   19E5u:A128u, class 06/04, header type 1
   (scouted 2026-12-24 info pci, machine cxl=on).
   Claim only; HDM/hotplug stay off. */
#define CXL_UP_VENDOR 0x19E5u
#define CXL_UP_DEVICE 0xA128u

static inline bool cxl_up_id_match(u16 vendor, u16 device){
    return vendor == CXL_UP_VENDOR &&
           device == CXL_UP_DEVICE;
}
static inline bool cxl_up_class_ok(u8 class_code, u8 subclass,
                                   u8 header_type){
    return class_code == 0x06u && subclass == 0x04u &&
           (header_type & 0x7Fu) == 1u;
}
static inline bool cxl_up_link_ok(u8 secbus){
    return secbus != 0u;
}
bool cxl_up_init(void);
#endif
