#ifndef LONGOS_ATIVGA_H
#define LONGOS_ATIVGA_H
#include "types.h"

/* s136 ATI Rage128-family VGA (PCI 1002:5046 rage128p,
   1002:5159 rv100). BAR0 is the linear framebuffer, BAR2
   the MMIO register aperture. This step claims the device
   as a secondary display, probes the framebuffer with a
   saved/restored dword, and reads an MMIO register dword.
   Native modeset beyond the firmware mode is not driven.
   Clean implementation from the Rage128 layout. */
static inline bool ativga_id_match(u16 vendor, u16 device){
    return vendor == 0x1002 &&
           (device == 0x5046 || device == 0x5159);
}
#define ATIVGA_FB_PROBE_OFF 0x1000u
#define ATIVGA_FB_PROBE_VAL 0x136A7155u
#define ATIVGA_MMIO_CHIP_ID_OFF 0xE4u
static inline bool ativga_reg_ok(u32 v){
    return v != 0 && v != 0xFFFFFFFFu;
}
bool ativga_init(void);
#endif
