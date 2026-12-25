#ifndef LONGOS_PXB_CXL_H
#define LONGOS_PXB_CXL_H
#include "types.h"

/* s161 QEMU pxb-cxl: CXL host bridge 1b36:000b,
   class 06/00, header type 0. The PCI id/class are
   shared with pxb-pcie (s151); the CXL face is the
   downstream cxl-rp (8086:7075, class 06/04) sitting
   on the expander bus (bus_nr). Claim only; HDM and
   hotplug stay off. */
#define PXB_CXL_VENDOR 0x1B36u
#define PXB_CXL_DEVICE 0x000Bu
#define PXB_CXL_RP_VENDOR 0x8086u
#define PXB_CXL_RP_DEVICE 0x7075u

static inline bool pxb_cxl_id_match(u16 vendor, u16 device){
    return vendor == PXB_CXL_VENDOR &&
           device == PXB_CXL_DEVICE;
}
static inline bool pxb_cxl_class_ok(u8 class_code,
                                    u8 subclass,
                                    u8 header_type){
    return class_code == 0x06u && subclass == 0x00u &&
           (header_type & 0x7Fu) == 0u;
}
static inline bool pxb_cxl_rp_match(u16 vendor, u16 device,
                                    u8 bus){
    return vendor == PXB_CXL_RP_VENDOR &&
           device == PXB_CXL_RP_DEVICE && bus != 0u;
}
static inline bool pxb_cxl_face_ok(bool bridge_ok,
                                   bool rp_found){
    return bridge_ok && rp_found;
}
bool pxb_cxl_init(void);
#endif
