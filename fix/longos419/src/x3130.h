#ifndef LONGOS_X3130_H
#define LONGOS_X3130_H
#include "types.h"

/* s151 TI XIO3130 PCIe switch: upstream 104c:8232
   (scouted 2026-12-24 info pci), downstream
   104c:8233 (pre-registered hypothesis), class
   06/04 bridges. Claim only; hotplug/power stay
   off. */
#define X3130_VENDOR     0x104Cu
#define X3130_UP_DEVICE  0x8232u
#define X3130_DN_DEVICE  0x8233u

static inline bool x3130_up_match(u16 vendor, u16 device){
    return vendor == X3130_VENDOR && device == X3130_UP_DEVICE;
}
static inline bool x3130_dn_match(u16 vendor, u16 device){
    return vendor == X3130_VENDOR && device == X3130_DN_DEVICE;
}
static inline bool x3130_class_ok(u8 class_code, u8 subclass){
    return class_code == 0x06u && subclass == 0x04u;
}
bool x3130_init(void);
#endif
