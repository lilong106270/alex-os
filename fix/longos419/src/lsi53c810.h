#ifndef LONGOS_LSI53C810_H
#define LONGOS_LSI53C810_H
#include "types.h"

/* s137 LSI53C810 PCI SCSI I/O processor (1000:0001): byte
   register file (IO BAR0 / MMIO BAR1), SCRIPTS processor.
   Registers: SCNTL0 0, SCNTL1 1, SCNTL2 2, SCNTL3 3,
   SCID 4, SXFER 5, SODL 6, SOCL 7, SFBR 8, SIDL 9,
   SBDL 10, SBCL 11, DSTAT 12, SSTAT0 13, SSTAT1 14,
   SSTAT2 15, DSA 16, TEMP 28, DFIFO 32, ISTAT 33,
   DBC 36, DCMD 39, DNAD 40, DSP 44, DSPS 48,
   SCRATCH 52, DMODE 56, DIEN 57, DWT 58, DCNTL 59.
   SCRIPTS: each instruction 2 dwords (opcode, operand).
   Block move opcode byte = initiator(0x08) | phase, low
   24 bits = byte count, operand = buffer address.
   Phases DATA_OUT 0 DATA_IN 1 CMD 2 STATUS 3 MSG_OUT 6
   MSG_IN 7. Clean implementation from the register and
   SCRIPTS instruction layout. */
static inline bool lsi810_id_match(u16 vendor, u16 device){
    return vendor == 0x1000 && device == 0x0001;
}
#define LSI_SCNTL0 0u
#define LSI_SCNTL1 1u
#define LSI_SCNTL2 2u
#define LSI_SCNTL3 3u
#define LSI_SCID   4u
#define LSI_SXFER  5u
#define LSI_SODL   6u
#define LSI_SOCL   7u
#define LSI_SFBR   8u
#define LSI_SIDL   9u
#define LSI_SBDL   10u
#define LSI_SBCL   11u
#define LSI_DSTAT  12u
#define LSI_SSTAT0 13u
#define LSI_SSTAT1 14u
#define LSI_SSTAT2 15u
#define LSI_DSA    16u
#define LSI_TEMP   28u
#define LSI_DFIFO  32u
#define LSI_ISTAT  33u
#define LSI_DBC    36u
#define LSI_DCMD   39u
#define LSI_DNAD   40u
#define LSI_DSP    44u
#define LSI_DSPS   48u
#define LSI_SCRATCH 52u
#define LSI_DMODE  56u
#define LSI_DIEN   57u
#define LSI_DWT    58u
#define LSI_DCNTL  59u
/* ISTAT bits */
#define LSI_ISTAT_INTF 0x01u
#define LSI_ISTAT_SIP  0x02u
#define LSI_ISTAT_DIP  0x04u
#define LSI_ISTAT_CON  0x08u
#define LSI_ISTAT_SEM  0x10u
#define LSI_ISTAT_SIGP 0x20u
#define LSI_ISTAT_SRST 0x40u
#define LSI_ISTAT_ABRT 0x80u
/* DSTAT bits */
#define LSI_DSTAT_IID  0x01u
#define LSI_DSTAT_SIR  0x02u
#define LSI_DSTAT_SSI  0x04u
#define LSI_DSTAT_WTD  0x08u
#define LSI_DSTAT_DFE  0x10u
#define LSI_DSTAT_BF   0x20u
#define LSI_DSTAT_MDPE 0x40u
#define LSI_DSTAT_DMAF 0x80u
/* SCRIPTS encodings */
#define LSI_PH_DATAOUT 0u
#define LSI_PH_DATAIN  1u
#define LSI_PH_CMD     2u
#define LSI_PH_STATUS  3u
#define LSI_PH_MSGOUT  6u
#define LSI_PH_MSGIN   7u
static inline u32 lsi_move_op(u32 phase, u32 count){
    return ((0x08u | phase) << 24) | (count & 0xFFFFFFu);
}
/* I/O SELECT with ATN, destination id in low byte. */
static inline u32 lsi_select_op(u32 id){
    return 0x47000000u | (id & 7u);
}
static inline u32 lsi_int_op(void){
    return 0x98080000u;
}
bool lsi53c810_init(void);
#endif
