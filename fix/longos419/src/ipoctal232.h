#ifndef LONGOS_IPOCTAL232_H
#define LONGOS_IPOCTAL232_H
#include "types.h"

/* s154 GE IP-Octal 232 IndustryPack card: eight
   16C550 UART channels behind the TEWS TPCI200
   carrier (1498:30C8, s150). Channel proof is the
   scratch register (+7) round-trip; LSR (+5)
   THRE bit is the sanity cross-check. */
#define IPOCTAL232_CARRIER_VENDOR 0x1498u
#define IPOCTAL232_CARRIER_DEVICE 0x30C8u
#define IPOCTAL232_REG_LSR     5u
#define IPOCTAL232_REG_SCRATCH 7u
#define IPOCTAL232_LSR_THRE    0x20u

static inline bool ipoctal232_carrier_match(u16 vendor, u16 device){
    return vendor == IPOCTAL232_CARRIER_VENDOR &&
           device == IPOCTAL232_CARRIER_DEVICE;
}
static inline bool ipoctal232_scratch_ok(u8 a, u8 b){
    return a == 0xA5u && b == 0x5Au;
}
static inline bool ipoctal232_lsr_ok(u8 lsr){
    return (lsr & IPOCTAL232_LSR_THRE) != 0 && lsr != 0xFFu;
}
bool ipoctal232_init(void);
#endif
