#ifndef LONGOS_MIOE3680_H
#define LONGOS_MIOE3680_H
#include "types.h"
#include "kvaser.h"

/* s143 Advantech MIOe-3680 / PCI-1680 class dual CAN
   card (13fe:c302): two SJA1000 controllers behind IO
   BARs (1KiB each). Register layout is the SJA1000
   PeliCAN map from kvaser.h; the window base/stride
   inside a BAR is proven by MOD reset state plus the
   acceptance-register roundtrip, not assumed. */
#define MIOE3680_VENDOR 0x13FEu
#define MIOE3680_DEVICE 0xC302u
static inline bool mioe3680_id_match(u16 vendor, u16 device){
    return vendor == MIOE3680_VENDOR &&
           device == MIOE3680_DEVICE;
}
/* Candidate window offsets inside a 1KiB IO BAR. */
static inline u32 mioe3680_window_off(u32 idx){
    static const u32 offs[4] = {0u, 0x100u, 0x200u, 0x300u};
    return idx < 4 ? offs[idx] : 0xFFFFFFFFu;
}
bool mioe3680_init(void);
#endif
