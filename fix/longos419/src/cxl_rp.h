#ifndef LONGOS_CXL_RP_H
#define LONGOS_CXL_RP_H
#include "types.h"

/* s152 QEMU cxl-rp root port: PCI bridge
   8086u:7075u, class 06/04, header type 1
   (scouted 2026-12-24 info pci, machine cxl=on).
   Claim only; HDM/hotplug stay off. */
#define CXL_RP_VENDOR 0x8086u
#define CXL_RP_DEVICE 0x7075u

static inline bool cxl_rp_id_match(u16 vendor, u16 device){
    return vendor == CXL_RP_VENDOR &&
           device == CXL_RP_DEVICE;
}
static inline bool cxl_rp_class_ok(u8 class_code, u8 subclass,
                                   u8 header_type){
    return class_code == 0x06u && subclass == 0x04u &&
           (header_type & 0x7Fu) == 1u;
}
static inline bool cxl_rp_link_ok(u8 secbus){
    return secbus != 0u;
}
bool cxl_rp_init(void);
#endif
