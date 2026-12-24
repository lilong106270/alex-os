#ifndef LONGOS_IPMI_ISA_BT_H
#define LONGOS_IPMI_ISA_BT_H
#include "types.h"
#include "ipmi_bt.h"

/* s148 ISA IPMI BT (block transfer) host interface,
   default IO base 0xE4 (QEMU isa-ipmi-bt ioport
   default 228): control +0, data +1, intmask +2.
   Same BT frame sequence as the s147 PCI BT:
   [len][netfn<<2][seq][cmd]. Absent hardware reads
   control as 0xFF (floating bus) and stays silent.
   Clean implementation. */
#define IPMI_ISA_BT_BASE 0xE4u
#define IPMI_ISA_BT_SEQ  0xB8u

static inline bool ipmi_isa_bt_present(u8 ctrl){
    return ctrl != 0xFFu;
}
static inline u16 ipmi_isa_bt_data_port(u16 base){
    return (u16)(base + 1u);
}
bool ipmi_isa_bt_init(void);
#endif
