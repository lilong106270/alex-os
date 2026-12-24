#ifndef LONGOS_IB700_H
#define LONGOS_IB700_H
#include "types.h"

/* s147 iBASE 700 ISA watchdog. Write-only IO:
   0x441-0x442 any write disables, 0x443-0x444 write
   enables with timeout index data&0xF mapping to
   seconds {30,28,26,...,2,0}; reads return 0xFF
   (no read handler), so presence cannot be probed
   by reading. Like i6300esb (s129) the selftest is
   gated on a rig-injected fw_cfg file opt/alex.s147:
   normal boots stay silent and never arm. With the
   gate file it arms a 2 s timeout and lets it expire
   (rig observes the reset); with opt/alex.s147off
   also present it arms then disables (rig observes
   a clean boot). Clean implementation. */
#define IB700_DISABLE_PORT 0x441u
#define IB700_ENABLE_PORT  0x443u
static inline u32 ib700_timeout_secs(u8 idx){
    static const u8 map[16] = {
        30,28,26,24,22,20,18,16,14,12,10,8,6,4,2,0
    };
    return map[idx & 0x0Fu];
}
static inline u8 ib700_idx_for_secs(u32 secs){
    for(u32 i = 0; i < 16; i++)
        if(ib700_timeout_secs((u8)i) == secs) return (u8)i;
    return 0xFFu;
}
bool ib700_init(void);
#endif
