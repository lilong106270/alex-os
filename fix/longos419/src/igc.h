#ifndef IGC_H
#define IGC_H
#include "types.h"
/* s110 P7: Intel I225/I226 2.5GbE (igc family), clean-room from
 * the public register/descriptor documentation. Advanced
 * descriptors, one TX/RX queue, polled. NOT verified on real
 * hardware (no QEMU model); descriptor encoding host-tested. */
#define IGC_MAX 2
u32 igc_init_all(void);
bool igc_id_match(u16 vendor, u16 device);
u32 igc_tx_desc_cmd(u32 len, bool eop);   /* cmd_type_len dword */
u32 igc_rx_desc_len(u32 status_len);      /* length field */
bool igc_rx_desc_done(u32 status_len);
#endif
