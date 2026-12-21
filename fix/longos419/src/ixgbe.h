#ifndef IXGBE_H
#define IXGBE_H
#include "types.h"
/* s110 P7: Intel 82599/X520/X540 10GbE (ixgbe family), clean-room
 * from public register/descriptor documentation. One TX/RX
 * queue, polled, advanced descriptors. NOT verified on real
 * hardware (no QEMU model); encoding host-tested. */
#define IXGBE_MAX 2
u32 ixgbe_init_all(void);
bool ixgbe_id_match(u16 vendor, u16 device);
u32 ixgbe_tx_desc_cmd(u32 len, bool eop);
u32 ixgbe_rx_desc_len(u32 status_len);
bool ixgbe_rx_desc_done(u32 status_len);
#endif
