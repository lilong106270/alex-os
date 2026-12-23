#ifndef LONGOS_DC390_H
#define LONGOS_DC390_H
#include "types.h"

/* s138 Tekram DC-390 (AM53C974A ESP core, subsystem 1de1:0390): ESP (53C94-family) registers at
   IO+reg*4 (reg 0..15), DMA registers at reg 0x10..0x17
   (IO+0x40..). ESP regs: TC lo/mid +0/+1, FIFO +2, CMD +3,
   STATUS(r)/BUSID(w) +4, INTR(r)/TIMEOUT(w) +5,
   SEQSTEP(r)/SYNCPERIOD(w) +6, FFLAGS(r)/SYNCOFFSET(w) +7,
   CFG1 +8, CCF +9, TEST +10, CFG2 +11, CFG3 +12,
   TCHI +14, CFG4 +15. Clean implementation from the ESP
   register/command layout. */
/* DC-390 carries the AMD 53C974A chip. QEMU dc390 presents
   vendor/device 1022:2020 with subsystem 1af4:1100 (rig
   s138 diag, indistinguishable from am53c974 by IDs); real
   Tekram boards carry subsystem 1de1:0390. Claim rule:
   subsystem match wins; otherwise the last AMD ESP device
   (the am53c974 driver claims the first). */
static inline bool dc390_id_match(u16 vendor, u16 device,
                                  u16 subvendor, u16 subdevice,
                                  bool is_last){
    if(vendor == 0x1de1 && device == 0x0390) return true;
    if(vendor != 0x1022 || device != 0x2020) return false;
    if(subvendor == 0x1de1 && subdevice == 0x0390) return true;
    return is_last;
}
#define DC390_ESP_OFF   0x40u
#define DC390_TCLO 0u
#define DC390_TCMID 1u
#define DC390_FIFO 2u
#define DC390_CMD 3u
#define DC390_STATUS 4u
#define DC390_BUSID 4u
#define DC390_INTR 5u
#define DC390_TIMEOUT 5u
#define DC390_SEQSTEP 6u
#define DC390_SYNCP 6u
#define DC390_FFLAGS 7u
#define DC390_SYNCOFF 7u
#define DC390_CFG1 8u
#define DC390_CCF 9u
#define DC390_CFG2 11u
#define DC390_CFG3 12u
#define DC390_TCHI 14u
#define DC390_CFG4 15u
/* Commands (bit7 = DMA, unused: PIO FIFO). */
#define DC390_CMD_NOP     0x00u
#define DC390_CMD_FLUSH   0x01u
#define DC390_CMD_RESET   0x02u
#define DC390_CMD_RBUS    0x03u
#define DC390_CMD_TI      0x10u
#define DC390_CMD_ICCSEQ  0x11u
#define DC390_CMD_MOK     0x12u
#define DC390_CMD_SATN    0x1Au
#define DC390_CMD_RATN    0x1Bu
#define DC390_CMD_SEL     0x41u
#define DC390_CMD_SELA    0x42u
#define DC390_CMD_SELAS   0x43u
/* Status: phase bits0-2 (IO=1 CD=2 MSG=4), TC-zero bit3,
   interrupt pending bit7. */
#define DC390_STAT_PHASE 0x07u
#define DC390_STAT_TCZ   0x08u
#define DC390_STAT_INTR  0x80u
#define DC390_PH_DATAOUT 0u
#define DC390_PH_DATAIN  1u
#define DC390_PH_CMD     2u
#define DC390_PH_STATUS  3u
#define DC390_PH_MSGOUT  6u
#define DC390_PH_MSGIN   7u
/* Interrupt register bits. */
#define DC390_INTR_S     0x01u
#define DC390_INTR_SATN  0x02u
#define DC390_INTR_RSEL  0x04u
#define DC390_INTR_IC    0x08u
#define DC390_INTR_SR    0x10u
#define DC390_INTR_DC    0x20u
#define DC390_INTR_ILL   0x40u
#define DC390_INTR_RST   0x80u
static inline u32 dc390_phase(u8 status){
    return status & DC390_STAT_PHASE;
}
static inline bool dc390_intr_ok(u8 intr){
    return (intr & (DC390_INTR_ILL | DC390_INTR_RST)) == 0;
}
bool dc390_init(void);
#endif
