#ifndef LONGOS_LSI53C895_H
#define LONGOS_LSI53C895_H
#include "types.h"

/* s138 LSI53C895A PCI SCSI I/O processor (1000:0012): byte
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
static inline bool lsi895_id_match(u16 vendor, u16 device){
    return vendor == 0x1000 && device == 0x0012;
}
#define L895_SCNTL0 0u
#define L895_SCNTL1 1u
#define L895_SCNTL2 2u
#define L895_SCNTL3 3u
#define L895_SCID   4u
#define L895_SXFER  5u
#define L895_SODL   6u
#define L895_SOCL   7u
#define L895_SFBR   8u
#define L895_SIDL   9u
#define L895_SBDL   10u
#define L895_SBCL   11u
#define L895_DSTAT  12u
#define L895_SSTAT0 13u
#define L895_SSTAT1 14u
#define L895_SSTAT2 15u
#define L895_DSA    16u
#define L895_TEMP   28u
#define L895_DFIFO  32u
#define L895_ISTAT  33u
#define L895_DBC    36u
#define L895_DCMD   39u
#define L895_DNAD   40u
#define L895_DSP    44u
#define L895_DSPS   48u
#define L895_SCRATCH 52u
#define L895_DMODE  56u
#define L895_DIEN   57u
#define L895_DWT    58u
#define L895_DCNTL  59u
/* ISTAT bits */
#define L895_ISTAT_INTF 0x01u
#define L895_ISTAT_SIP  0x02u
#define L895_ISTAT_DIP  0x04u
#define L895_ISTAT_CON  0x08u
#define L895_ISTAT_SEM  0x10u
#define L895_ISTAT_SIGP 0x20u
#define L895_ISTAT_SRST 0x40u
#define L895_ISTAT_ABRT 0x80u
/* DSTAT bits */
#define L895_DSTAT_IID  0x01u
#define L895_DSTAT_SIR  0x02u
#define L895_DSTAT_SSI  0x04u
#define L895_DSTAT_WTD  0x08u
#define L895_DSTAT_DFE  0x10u
#define L895_DSTAT_BF   0x20u
#define L895_DSTAT_MDPE 0x40u
#define L895_DSTAT_DMAF 0x80u
/* SCRIPTS encodings */
#define L895_PH_DATAOUT 0u
#define L895_PH_DATAIN  1u
#define L895_PH_CMD     2u
#define L895_PH_STATUS  3u
#define L895_PH_MSGOUT  6u
#define L895_PH_MSGIN   7u
static inline u32 l895_move_op(u32 phase, u32 count){
    return ((0x08u | phase) << 24) | (count & 0xFFFFFFu);
}
/* I/O SELECT with ATN, destination id in low byte. */
static inline u32 l895_select_op(u32 id){
    return 0x47000000u | (id & 7u);
}
static inline u32 l895_int_op(void){
    return 0x98080000u;
}
bool lsi53c895_init(void);
#endif
