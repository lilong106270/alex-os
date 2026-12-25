#ifndef LONGOS_ICH9_LPC_H
#define LONGOS_ICH9_LPC_H
#include "types.h"

/* s162 LPC/ISA bridge claim: ich9 LPC 8086:2918 / piix3 ISA 8086:7000
   class 0x06/0x01. Chipset-resident
   face (present every q35/i440fx boot). Claim
   only, no configuration writes. Absent stays
   silent. Clean implementation from the PCI
   class/ID layout. */
static inline bool ich9_lpc_id_match(u16 vendor,
                                   u16 device){
    return vendor == 0x8086u &&
           (device == 0x2918u ||
            device == 0x7000u);
}
static inline bool ich9_lpc_class_ok(u8 class_code,
                                   u8 subclass){
    return class_code == 0x06u &&
           subclass == 0x01u;
}
bool ich9_lpc_init(void);
#endif
