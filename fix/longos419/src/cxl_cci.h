#ifndef LONGOS_CXL_CCI_H
#define LONGOS_CXL_CCI_H
#include "types.h"

/* s154 QEMU cxl-switch-mailbox-cci: 19E5u:A123u,
   class 0C/0B (scouted 2026-12-24 info pci,
   bus=ds0,target=us0). Claim only; no mailbox
   commands are issued. */
#define CXL_CCI_VENDOR 0x19E5u
#define CXL_CCI_DEVICE 0xA123u

static inline bool cxl_cci_id_match(u16 vendor, u16 device){
    return vendor == CXL_CCI_VENDOR &&
           device == CXL_CCI_DEVICE;
}
static inline bool cxl_cci_class_ok(u8 class_code, u8 subclass){
    return class_code == 0x0Cu && subclass == 0x0Bu;
}
bool cxl_cci_init(void);
#endif
