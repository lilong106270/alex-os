#ifndef ATH5K_H
#define ATH5K_H
#include "types.h"
/* O40 (gap-audit P0): Atheros AR5k (5210/5211/5212/5413/5414/5424)
   Wi-Fi driver: PCI probe + MAC bring-up scaffolding + descriptor
   rings, glued to the dot11 soft-MAC core (dot11.c, host-verified).
   Registers via wifi_register_driver() when silicon is present.
   The RF/PHY programming tables are isolated in ath5k_hw_reset()
   and are the one part that can only be validated on real hardware
   (scheduled with the field-boot session); everything protocol-side
   is covered by tools/test_dot11_host.c. */
bool ath5k_init(void);
#endif
