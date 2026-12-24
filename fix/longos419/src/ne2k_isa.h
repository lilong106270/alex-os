#ifndef LONGOS_NE2K_ISA_H
#define LONGOS_NE2K_ISA_H
#include "types.h"
#include "ne2k.h"

/* s149 ISA NE2000 / DP8390 (jumpered io bases; 0x320
   probed first: at 0x300 this guest's SMC/SB16 probe
   region left RX dead in rig diag1-6 while TX/PROM
   worked, 0x320 DHCP-verified). Same
   core and on-card buffer layout as the s126 PCI
   part; presence gate is CR write/readback, MAC from
   the PROM in word mode (each byte doubled). */
static inline u16 ne2k_isa_base(u32 idx){
    static const u16 bases[4] = {0x320, 0x300, 0x340, 0x360};
    return idx < 4 ? bases[idx] : 0;
}
/* After writing CR=0x21 (stop + abort DMA, page 0)
   a real DP8390 reads CR back with STA clear and
   STP set; a floating ISA bus reads 0xFF. */
static inline bool ne2k_isa_cr_present(u8 cr){
    return (cr & 0x3Fu) == 0x21u;
}
static inline bool ne2k_isa_mac_ok(const u8 mac[6]){
    if(mac[0] & 1u) return false;          /* multicast */
    u8 any = 0, all = 0xFF;
    for(u32 k = 0; k < 6; k++){ any |= mac[k]; all &= mac[k]; }
    return any != 0 && all != 0xFF;
}
bool ne2k_isa_init(void);
#endif
