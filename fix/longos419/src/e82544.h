#ifndef LONGOS_E82544_H
#define LONGOS_E82544_H
#include "types.h"

/* s156 Intel 82544GC Gigabit Ethernet (PCI
   8086:100c). The e1000 backend in net.c claimed
   100e/100f/1010/1075-1078/10d3 only; s156 adds
   100c to that ID table (patch_s156_net, net.c is
   restored every build) so the 82544GC takes the
   same polled RX/TX ring + DHCP data path. */
#define E82544_VENDOR 0x8086u
#define E82544_DEVICE 0x100Cu

static inline bool e82544_id_match(u16 vendor, u16 device){
    return vendor == E82544_VENDOR &&
           device == E82544_DEVICE;
}
#endif
