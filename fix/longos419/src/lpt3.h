#ifndef LONGOS_LPT3_H
#define LONGOS_LPT3_H
#include "types.h"

/* s161 ISA parallel port LPT3 (SPP at 0x3BC).
   lpt.c (s142) drives LPT1 0x378, lpt2.c (s160)
   LPT2 0x278; the third parallel port was
   uncovered. Same SPP register layout: data +0,
   status +1, control +2. Status BUSY 0x80
   inverted, SELECT 0x10. Absent port floats
   status 0xFF. */
#define LPT3_BASE        0x3BCu
#define LPT3_REG_DATA    0x00u
#define LPT3_REG_STATUS  0x01u
#define LPT3_REG_CONTROL 0x02u
#define LPT3_ST_BUSY     0x80u
#define LPT3_ST_SELECT   0x10u
#define LPT3_CTL_STROBE    0x01u
#define LPT3_CTL_AUTOFD    0x02u
#define LPT3_CTL_INIT      0x04u
#define LPT3_CTL_SELECT_IN 0x08u
#define LPT3_CTL_IDLE    (LPT3_CTL_INIT | LPT3_CTL_SELECT_IN)
#define LPT3_CTL_STROBED (LPT3_CTL_IDLE | LPT3_CTL_STROBE)
#define LPT3_PROBE_BYTE  0xA5u
#define LPT3_MSG         "ALEXS161"
#define LPT3_MSG_LEN     8u

static inline bool lpt3_status_present(u8 status){
    return status != 0xFFu;
}
static inline bool lpt3_status_ready(u8 status){
    return (status & LPT3_ST_SELECT) != 0 &&
           (status & LPT3_ST_BUSY) != 0;
}
static inline u8 lpt3_control_readback_mask(void){
    return (u8)(LPT3_CTL_STROBE | LPT3_CTL_AUTOFD |
                LPT3_CTL_INIT | LPT3_CTL_SELECT_IN);
}
static inline bool lpt3_control_matches(u8 written,
                                        u8 read){
    return (written & lpt3_control_readback_mask()) ==
           (read & lpt3_control_readback_mask());
}
bool lpt3_init(void);
#endif
