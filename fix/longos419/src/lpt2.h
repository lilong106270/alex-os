#ifndef LONGOS_LPT2_H
#define LONGOS_LPT2_H
#include "types.h"

/* s160 ISA parallel port LPT2 (SPP at 0x278).
   lpt.c (s142) drives only LPT1 0x378; the second
   parallel port was uncovered. Same SPP register
   layout: data +0, status +1, control +2. Status
   BUSY 0x80 inverted, SELECT 0x10. Absent port
   floats status 0xFF. */
#define LPT2_BASE        0x278u
#define LPT2_REG_DATA    0x00u
#define LPT2_REG_STATUS  0x01u
#define LPT2_REG_CONTROL 0x02u
#define LPT2_ST_BUSY     0x80u
#define LPT2_ST_SELECT   0x10u
#define LPT2_CTL_STROBE    0x01u
#define LPT2_CTL_AUTOFD    0x02u
#define LPT2_CTL_INIT      0x04u
#define LPT2_CTL_SELECT_IN 0x08u
#define LPT2_CTL_IDLE    (LPT2_CTL_INIT | LPT2_CTL_SELECT_IN)
#define LPT2_CTL_STROBED (LPT2_CTL_IDLE | LPT2_CTL_STROBE)
#define LPT2_PROBE_BYTE  0xA5u
#define LPT2_MSG         "ALEXS160"
#define LPT2_MSG_LEN     8u

static inline bool lpt2_status_present(u8 status){
    return status != 0xFFu;
}
static inline bool lpt2_status_ready(u8 status){
    return (status & LPT2_ST_SELECT) != 0 &&
           (status & LPT2_ST_BUSY) != 0;
}
static inline u8 lpt2_control_readback_mask(void){
    return (u8)(LPT2_CTL_STROBE | LPT2_CTL_AUTOFD |
                LPT2_CTL_INIT | LPT2_CTL_SELECT_IN);
}
static inline bool lpt2_control_matches(u8 written,
                                        u8 read){
    return (written & lpt2_control_readback_mask()) ==
           (read & lpt2_control_readback_mask());
}
bool lpt2_init(void);
#endif
