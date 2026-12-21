#ifndef R8169_H
#define R8169_H
#include "types.h"
/* s109 P7: Realtek RTL8111/8168 (r8169 family) gigabit driver,
 * clean-room from the public register/descriptor documentation.
 * Multi-instance by design: per-device state array, up to
 * R8169_MAX cards claimed (same-backend multi-device). Polled,
 * single TX/RX descriptor ring each, like the other backends.
 * NOT yet verified on real hardware (spare host RTL8111/8168
 * rev 15 is the first target); descriptor encoding is covered
 * by host unit tests. */
#define R8169_MAX 4
u32 r8169_init_all(void);   /* returns cards registered */
/* pure descriptor helpers (host-testable) */
u32 r8169_tx_opts1(u32 len, bool eor);
u32 r8169_rx_opts1(u32 bufsize, bool eor);
bool r8169_desc_owned(u32 opts1);
u32 r8169_rx_len(u32 opts1);
#endif
