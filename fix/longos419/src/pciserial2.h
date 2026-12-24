#ifndef LONGOS_PCISERIAL2_H
#define LONGOS_PCISERIAL2_H
#include "types.h"

/* s147 Red Hat/QEMU multiport PCI serial: 1b36:0003
   is the 2-port card, 1b36:0004 the 4-port card;
   all ports are 16550 UARTs in the single IO BAR0
   at stride 8 (rig-diag1: only one IO BAR present;
   register layout in pciserial.h). Clean
   implementation. */
static inline u32 pciserial2_ports(u16 vendor, u16 device){
    if(vendor != 0x1b36u) return 0;
    if(device == 0x0003u) return 2;
    if(device == 0x0004u) return 4;
    return 0;
}
static inline bool pciserial2_mask_ok(u32 ports, u32 loop_mask){
    if(ports == 0 || ports > 4) return false;
    return loop_mask == ((1u << ports) - 1u);
}
#define PCISERIAL2_STRIDE 8u
static inline u16 pciserial2_port_io(u16 bar0, u32 port){
    return (u16)(bar0 + port * PCISERIAL2_STRIDE);
}
bool pciserial2_init(void);
#endif
