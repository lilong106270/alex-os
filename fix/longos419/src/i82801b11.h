#ifndef LONGOS_I82801B11_H
#define LONGOS_I82801B11_H
#include "types.h"

/* s153 Intel 82801 PCI bridge (i82801b11-bridge): PCI bridge
   8086u:244Eu, class 06/04, header type 1
   (scouted 2026-12-24 info pci).
   Claim only; hotplug/power stay off. */
#define I82801B11_VENDOR 0x8086u
#define I82801B11_DEVICE 0x244Eu

static inline bool i82801b11_id_match(u16 vendor, u16 device){
    return vendor == I82801B11_VENDOR &&
           device == I82801B11_DEVICE;
}
static inline bool i82801b11_class_ok(u8 class_code, u8 subclass,
                                   u8 header_type){
    return class_code == 0x06u && subclass == 0x04u &&
           (header_type & 0x7Fu) == 1u;
}
static inline bool i82801b11_link_ok(u8 secbus){
    return secbus != 0u;
}
bool i82801b11_init(void);
#endif
