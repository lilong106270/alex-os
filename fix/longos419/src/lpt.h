#ifndef LONGOS_LPT_H
#define LONGOS_LPT_H
#include "types.h"

/* s142 ISA parallel port (SPP): data 0x378, status
   0x379, control 0x37A on LPT1. Status bits: BUSY
   0x80 (inverted), ACK 0x40, PE 0x20, SELECT 0x10,
   ERROR 0x08 (inverted). Control bits: STROBE 0x01
   (inverted on the wire), AUTOFD 0x02, INIT 0x04,
   SELECT_IN 0x08, IRQ_EN 0x10, DIR 0x20. Clean
   implementation from the SPP register layout. */
#define LPT_BASE        0x378u
#define LPT_REG_DATA    0x00u
#define LPT_REG_STATUS  0x01u
#define LPT_REG_CONTROL 0x02u

#define LPT_ST_BUSY     0x80u
#define LPT_ST_ACK      0x40u
#define LPT_ST_PE       0x20u
#define LPT_ST_SELECT   0x10u
#define LPT_ST_ERROR    0x08u

#define LPT_CTL_STROBE    0x01u
#define LPT_CTL_AUTOFD    0x02u
#define LPT_CTL_INIT      0x04u
#define LPT_CTL_SELECT_IN 0x08u
#define LPT_CTL_IRQ_EN    0x10u
#define LPT_CTL_DIR       0x20u

/* Idle control value: INIT + SELECT_IN asserted, strobe
   deasserted. A byte is sent by raising STROBE and
   dropping it again (one edge latches on real SPP and
   on the QEMU model; doing both covers either). */
#define LPT_CTL_IDLE    (LPT_CTL_INIT | LPT_CTL_SELECT_IN)
#define LPT_CTL_STROBED (LPT_CTL_IDLE | LPT_CTL_STROBE)
#define LPT_PROBE_BYTE  0xA5u
#define LPT_MSG         "ALEXS142"
#define LPT_MSG_LEN     8u

static inline bool lpt_status_present(u8 status){
    return status != 0xFFu;
}
static inline bool lpt_status_ready(u8 status){
    /* Printer selected and not busy (BUSY is inverted:
       bit set means ready). */
    return (status & LPT_ST_SELECT) != 0 &&
           (status & LPT_ST_BUSY) != 0;
}
static inline u8 lpt_control_readback_mask(void){
    return (u8)(LPT_CTL_STROBE | LPT_CTL_AUTOFD |
                LPT_CTL_INIT | LPT_CTL_SELECT_IN);
}
static inline bool lpt_control_matches(u8 written, u8 read){
    return (written & lpt_control_readback_mask()) ==
           (read & lpt_control_readback_mask());
}
bool lpt_init(void);
#endif
