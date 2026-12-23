#ifndef LONGOS_AM53C974_H
#define LONGOS_AM53C974_H
#include "types.h"

/* s137 AMD Am53C974 PCscsi (PCI 1022:2020): ESP (53C94-family) registers at
   IO+reg*4 (reg 0..15), DMA registers at reg 0x10..0x17
   (IO+0x40..). ESP regs: TC lo/mid +0/+1, FIFO +2, CMD +3,
   STATUS(r)/BUSID(w) +4, INTR(r)/TIMEOUT(w) +5,
   SEQSTEP(r)/SYNCPERIOD(w) +6, FFLAGS(r)/SYNCOFFSET(w) +7,
   CFG1 +8, CCF +9, TEST +10, CFG2 +11, CFG3 +12,
   TCHI +14, CFG4 +15. Clean implementation from the ESP
   register/command layout. */
static inline bool am53_id_match(u16 vendor, u16 device){
    return vendor == 0x1022 && device == 0x2020;
}
#define AM53_ESP_OFF   0x40u
#define AM53_TCLO 0u
#define AM53_TCMID 1u
#define AM53_FIFO 2u
#define AM53_CMD 3u
#define AM53_STATUS 4u
#define AM53_BUSID 4u
#define AM53_INTR 5u
#define AM53_TIMEOUT 5u
#define AM53_SEQSTEP 6u
#define AM53_SYNCP 6u
#define AM53_FFLAGS 7u
#define AM53_SYNCOFF 7u
#define AM53_CFG1 8u
#define AM53_CCF 9u
#define AM53_CFG2 11u
#define AM53_CFG3 12u
#define AM53_TCHI 14u
#define AM53_CFG4 15u
/* Commands (bit7 = DMA, unused: PIO FIFO). */
#define AM53_CMD_NOP     0x00u
#define AM53_CMD_FLUSH   0x01u
#define AM53_CMD_RESET   0x02u
#define AM53_CMD_RBUS    0x03u
#define AM53_CMD_TI      0x10u
#define AM53_CMD_ICCSEQ  0x11u
#define AM53_CMD_MOK     0x12u
#define AM53_CMD_SATN    0x1Au
#define AM53_CMD_RATN    0x1Bu
#define AM53_CMD_SEL     0x41u
#define AM53_CMD_SELA    0x42u
#define AM53_CMD_SELAS   0x43u
/* Status: phase bits0-2 (IO=1 CD=2 MSG=4), TC-zero bit3,
   interrupt pending bit7. */
#define AM53_STAT_PHASE 0x07u
#define AM53_STAT_TCZ   0x08u
#define AM53_STAT_INTR  0x80u
#define AM53_PH_DATAOUT 0u
#define AM53_PH_DATAIN  1u
#define AM53_PH_CMD     2u
#define AM53_PH_STATUS  3u
#define AM53_PH_MSGOUT  6u
#define AM53_PH_MSGIN   7u
/* Interrupt register bits. */
#define AM53_INTR_S     0x01u
#define AM53_INTR_SATN  0x02u
#define AM53_INTR_RSEL  0x04u
#define AM53_INTR_IC    0x08u
#define AM53_INTR_SR    0x10u
#define AM53_INTR_DC    0x20u
#define AM53_INTR_ILL   0x40u
#define AM53_INTR_RST   0x80u
static inline u32 am53_phase(u8 status){
    return status & AM53_STAT_PHASE;
}
static inline bool am53_intr_ok(u8 intr){
    return (intr & (AM53_INTR_ILL | AM53_INTR_RST)) == 0;
}
bool am53c974_init(void);
#endif
