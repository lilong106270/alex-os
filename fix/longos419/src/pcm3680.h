#ifndef LONGOS_PCM3680_H
#define LONGOS_PCM3680_H
#include "types.h"
#include "kvaser.h"

/* s144 Advantech PCM-3680 dual CAN card (13fe:c002):
   two SJA1000 controllers behind 256B IO BARs (one per
   channel). Register layout is the SJA1000 PeliCAN map
   from kvaser.h; the window base/stride inside a BAR
   is proven by MOD reset state plus the acceptance-
   register roundtrip, not assumed. */
#define PCM3680_VENDOR 0x13FEu
#define PCM3680_DEVICE 0xC002u
static inline bool pcm3680_id_match(u16 vendor, u16 device){
    return vendor == PCM3680_VENDOR &&
           device == PCM3680_DEVICE;
}
/* Candidate window offsets inside an IO BAR. */
static inline u32 pcm3680_window_off(u32 idx){
    static const u32 offs[4] = {0u, 0x100u, 0x200u, 0x300u};
    return idx < 4 ? offs[idx] : 0xFFFFFFFFu;
}
bool pcm3680_init(void);
#endif
