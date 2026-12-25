#ifndef LONGOS_PIIX4_PM_H
#define LONGOS_PIIX4_PM_H
#include "types.h"

/* s163 PIIX4 PM bridge claim: 8086:7113 class
   0x06/0x80 (i440fx chipset-resident ACPI PM /
   SMBus function; smbus_id_match does not cover
   7113). Claim only: PMBA (config 0x40) and
   SMBBA (config 0x90) read back, no config
   writes. Absent (q35) stays silent. Clean
   implementation from the PCI class/ID layout. */
static inline bool piix4_pm_id_match(u16 vendor,
                                     u16 device){
    return vendor == 0x8086u && device == 0x7113u;
}
static inline bool piix4_pm_class_ok(u8 class_code,
                                     u8 subclass){
    return class_code == 0x06u &&
           subclass == 0x80u;
}
bool piix4_pm_init(void);
#endif
