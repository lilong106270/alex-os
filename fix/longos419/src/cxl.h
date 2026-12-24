#ifndef LONGOS_CXL_H
#define LONGOS_CXL_H
#include "types.h"

/* s148 CXL Type-3 memory device claim (PCI endpoint
   behind a pxb-cxl host bridge + cxl-rp root port).
   CXL consortium vendor 1E98; the host bridge and
   root port are header-type-1 bridges, the Type-3
   device is the header-type-0 endpoint with MMIO
   BARs (BAR0 component registers, BAR2 device
   registers/mailbox). Claim + register readback
   only; HDM decoder / memory mapping not enabled.
   Clean implementation. */
#define CXL_VENDOR 0x1E98u
#define CXL_CLASS_MEMORY 0x05u

static inline bool cxl_candidate(u16 vendor, u8 class_code){
    return vendor == CXL_VENDOR ||
           class_code == CXL_CLASS_MEMORY;
}
static inline bool cxl_is_endpoint(u8 header_type){
    return (header_type & 0x7Fu) == 0;
}
static inline bool cxl_reg_ok(u32 v){
    return v != 0xFFFFFFFFu;
}
bool cxl_init(void);
#endif
