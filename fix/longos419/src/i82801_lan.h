#ifndef LONGOS_I82801_LAN_H
#define LONGOS_I82801_LAN_H
#include "types.h"

/* s155 QEMU i82801: ICH2 integrated LAN 8086:2449,
   class 02/00 (scouted 2026-12-25 info pci).
   eepro100 claims only 1229/1209 and the e1000
   table has no 2449, so this ID was uncovered.
   Claim + SCB status read over the I/O BAR only;
   no netdev data path is attached. */
#define I82801_LAN_VENDOR 0x8086u
#define I82801_LAN_DEVICE 0x2449u

static inline bool i82801_lan_id_match(u16 vendor, u16 device){
    return vendor == I82801_LAN_VENDOR &&
           device == I82801_LAN_DEVICE;
}
static inline bool i82801_lan_class_ok(u8 class_code, u8 subclass){
    return class_code == 0x02u && subclass == 0x00u;
}
static inline bool i82801_lan_iobar_ok(u8 is_io, u64 bar){
    return is_io && bar != 0 && bar < 0x10000u;
}
bool i82801_lan_init(void);
#endif
