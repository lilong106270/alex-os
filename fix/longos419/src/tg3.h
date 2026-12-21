#ifndef TG3_H
#define TG3_H
#include "types.h"
/* s110 P7: Broadcom NetXtreme (tg3 family) recognition + clean-
 * room descriptor encoding. Full claim deferred: tg3 needs
 * firmware-mediated PHY/NVRAM bring-up that cannot be verified
 * without hardware (no QEMU model), so this stage recognises
 * the family, logs it loudly, and host-tests the descriptor
 * formats instead of faking a working NIC. */
u32 tg3_scan(void);            /* returns devices recognised */
bool tg3_id_match(u16 vendor, u16 device);
u32 tg3_tx_desc_flags(u32 len, bool eop);
u32 tg3_rx_desc_len(u32 len_flags);
bool tg3_rx_desc_error(u32 len_flags);
#endif
