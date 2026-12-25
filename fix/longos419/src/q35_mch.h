#ifndef LONGOS_Q35_MCH_H
#define LONGOS_Q35_MCH_H
#include "types.h"

/* s162 host bridge claim: q35 MCH 8086:29c0 / i440fx 8086:1237
   class 0x06/0x00. Chipset-resident
   face (present every q35/i440fx boot). Claim
   only, no configuration writes. Absent stays
   silent. Clean implementation from the PCI
   class/ID layout. */
static inline bool q35_mch_id_match(u16 vendor,
                                   u16 device){
    return vendor == 0x8086u &&
           (device == 0x29C0u ||
            device == 0x1237u);
}
static inline bool q35_mch_class_ok(u8 class_code,
                                   u8 subclass){
    return class_code == 0x06u &&
           subclass == 0x00u;
}
bool q35_mch_init(void);
#endif
