#ifndef LONGOS_CXL_H
#define LONGOS_CXL_H
#include "types.h"

/* s148 CXL Type-3 memory device claim (PCI endpoint
   behind a pxb-cxl host bridge + cxl-rp root port).
   Rig diag1 (monitor info pci) convicted the real
   ids: pxb-cxl needs bus_nr set or the root port
   sits on bus 0 unconfigured and the Type-3 device
   is invisible; with bus_nr=16 the device appears
   as 8086:0D93 class 12/82 (not consortium 1E98 /
   class 05 as pre-registered), BAR0 component
   registers, BAR2 device registers/mailbox.
   Claim + register readback only; HDM decoder /
   memory mapping not enabled. Clean implementation. */
#define CXL_VENDOR 0x8086u
#define CXL_DEVICE 0x0D93u
#define CXL_CLASS 0x12u
#define CXL_SUBCLASS 0x82u

static inline bool cxl_candidate(u16 vendor, u16 device,
                                 u8 class_code, u8 subclass){
    return (vendor == CXL_VENDOR && device == CXL_DEVICE) ||
           (class_code == CXL_CLASS &&
            subclass == CXL_SUBCLASS);
}
static inline bool cxl_is_endpoint(u8 header_type){
    return (header_type & 0x7Fu) == 0;
}
static inline bool cxl_reg_ok(u32 v){
    return v != 0xFFFFFFFFu;
}
bool cxl_init(void);
#endif
