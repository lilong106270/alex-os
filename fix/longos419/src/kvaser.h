#ifndef LONGOS_KVASER_H
#define LONGOS_KVASER_H
#include "types.h"

/* s140 Kvaser PCI CAN-S (10e8:8406): AMCC S5920 bridge +
   Philips SJA1000 CAN controller + Xilinx glue, IO BARs.
   SJA1000 registers (PeliCAN): MOD 0 (RM reset-mode bit0,
   AFM bit3), CMR 1, SR 2, IR 3, IER 4, BTR0 6, BTR1 7,
   OCR 8, ACR0..3 16..19, AMR0..3 20..23, CDR 31 (CAN
   mode bit7, clock divider bits2:0). Configuration
   registers are writable only in reset mode. Clean
   implementation from the SJA1000 register layout. */
#define KVASER_VENDOR 0x10E8u
#define KVASER_DEVICE 0x8406u
#define SJA_REG_MOD  0u
#define SJA_REG_CMR  1u
#define SJA_REG_SR   2u
#define SJA_REG_IR   3u
#define SJA_REG_IER  4u
#define SJA_REG_BTR0 6u
#define SJA_REG_BTR1 7u
#define SJA_REG_OCR  8u
#define SJA_REG_ACR0 16u
#define SJA_REG_AMR0 20u
#define SJA_REG_CDR  31u
#define SJA_MOD_RM   0x01u
#define SJA_CDR_CAN_MODE 0x80u
static inline bool kvaser_id_match(u16 vendor, u16 device){
    return vendor == KVASER_VENDOR && device == KVASER_DEVICE;
}
static inline bool sja_mod_reset(u8 mod){
    return mod != 0xFFu && (mod & SJA_MOD_RM) != 0;
}
static inline u32 sja_reg_off(u32 reg, u32 stride){
    return reg * stride;
}
bool kvaser_init(void);
#endif
