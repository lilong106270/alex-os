#ifndef LONGOS_PVPANIC_H
#define LONGOS_PVPANIC_H
#include "types.h"

/* s129 pvpanic-pci (PCI 1b36:0011), BAR0 IO port. Reading the
   port returns the supported-event bitmap; writing an event
   byte notifies the hypervisor (QMP GUEST_PANICKED). Clean
   implementation from the pvpanic device layout. */
#define PVPANIC_EV_PANICKED    0x01
#define PVPANIC_EV_CRASHLOADED 0x02

static inline bool pvpanic_id_match(u16 vendor, u16 device){
    return vendor == 0x1b36 && device == 0x0011;
}
static inline bool pvpanic_caps_ok(u8 caps){
    return (caps & PVPANIC_EV_PANICKED) != 0;
}
bool pvpanic_init(void);
#endif
