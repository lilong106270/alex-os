#ifndef REALHW_H
#define REALHW_H
#include "types.h"
/* s109 P7: spare-host real-hardware bring-up support.
 * - EFI RuntimeServices captured in efi_main (g_efi_rt): SetVariable
 *   BootNext + ResetSystem for OS switching.
 * - Watchdog: armed with a deadline; on expiry the machine resets.
 *   Design: Ubuntu sets BootNext=Alex one-time, so a plain reset
 *   from Alex falls back to BootOrder (Ubuntu) -- services return
 *   even if Alex wedges. Explicit BootNext entry optional.
 * - Remote shell: TCP 2323 line commands (status/netdev/watchdog/
 *   bootnext/reboot/help) so Alex is controllable headless. */
void realhw_init(void);                 /* start watchdog+shell threads */
bool realhw_set_bootnext(u16 entry);    /* EFI SetVariable BootNext */
void realhw_reset(void);                /* ResetSystem cold, fallback */
void realhw_watchdog_arm(u32 seconds);  /* 0 = disarm */
u32 realhw_watchdog_remaining(void);    /* seconds, 0 = disarmed */
#endif
