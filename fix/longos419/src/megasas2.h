#ifndef LONGOS_MEGASAS2_H
#define LONGOS_MEGASAS2_H
#include "types.h"
#include "megasas.h"

/* s133 LSI MegaRAID SAS 2108 (PCI 1000:0079, gen2 MFI),
   MMIO register window (rig evidence: same offsets as
   gen1; reg+0x18 read B45003F0 READY, the pre-registered
   0x30/0x34/0x44 gen2 map read 0/FFFFFFFF): outbound_msg0
   0x18 (firmware state bits31:28: READY 0xb, OPERATIONAL
   0xc), outbound_doorbell 0x2c (write 0x07 to leave
   OPERATIONAL for READY), inbound_queue_port 0x40 (write
   frame_addr | count<<1 | 1). Frame/DCMD/LD-list layout is
   the shared MFI layout in megasas.h (s132).
   Clean implementation from the MFI interface layout. */
#define MEGASAS2_REG_OMSG0 0x18u
#define MEGASAS2_REG_ODB   0x2cu
#define MEGASAS2_REG_IQP   0x40u

static inline bool megasas2_id_match(u16 vendor, u16 device){
    return vendor == 0x1000 && device == 0x0079;
}
bool megasas2_init(void);
#endif
