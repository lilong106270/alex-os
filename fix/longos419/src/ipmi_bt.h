#ifndef LONGOS_IPMI_BT_H
#define LONGOS_IPMI_BT_H
#include "types.h"

/* s147 PCI IPMI BT (block transfer) host interface.
   PCI class 0C/07 prog-if 2 = BT (0 SMIC, 1 KCS).
   Two registers in BAR0: control and data (offset
   order confirmed by rig diag: control +0, data
   +1). Control bits: CLR_WR_PTR 0x01, CLR_RD_PTR
   0x02, H2B_ATN 0x04, B2H_ATN 0x08, SMS_ATN 0x10,
   HBUSY 0x40, BBUSY 0x80. A BT message is a length byte
   followed by that many payload bytes (netfn<<2,
   command, data...). Clean implementation. */
#define IPMI_BT_CLASS    0x0Cu
#define IPMI_BT_SUBCLASS 0x07u
#define IPMI_BT_PROG     0x02u
#define IPMI_BT_CLR_WR_PTR 0x01u
#define IPMI_BT_CLR_RD_PTR 0x02u
#define IPMI_BT_H2B_ATN    0x04u
#define IPMI_BT_B2H_ATN    0x08u
#define IPMI_BT_SMS_ATN    0x10u
static inline bool ipmi_bt_match(u8 class_code, u8 subclass,
                                 u8 prog_if){
    return class_code == IPMI_BT_CLASS &&
           subclass == IPMI_BT_SUBCLASS &&
           prog_if == IPMI_BT_PROG;
}
static inline u8 ipmi_bt_msg_len(u32 payload_len){
    return (u8)(payload_len & 0xFFu);
}
static inline bool ipmi_bt_len_ok(u8 len, u32 capacity){
    return len >= 3 && (u32)len <= capacity;
}
bool ipmi_bt_init(void);
#endif
