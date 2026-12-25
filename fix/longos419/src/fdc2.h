#ifndef LONGOS_FDC2_H
#define LONGOS_FDC2_H
#include "types.h"

/* s159 ISA floppy second controller (82077AA,
   IO 0x370, IRQ6 shared, DMA2 shared). fdc.c
   (s138) drives the first controller at 0x3F0;
   the second at 0x370 was uncovered. Claim face:
   MSR (0x374) RQM ready plus VERSION command
   (0x10) answering 0x90 over FIFO (0x375).
   Absent controller floats the bus. No DMA or
   data path is wired yet. */
#define FDC2_BASE 0x370u
#define FDC2_DOR  (FDC2_BASE + 2u)
#define FDC2_MSR  (FDC2_BASE + 4u)
#define FDC2_FIFO (FDC2_BASE + 5u)
#define FDC2_MSR_RQM 0x80u
#define FDC2_MSR_DIO 0x40u
#define FDC2_CMD_VERSION 0x10u
#define FDC2_VERSION_82077 0x90u

static inline bool fdc2_msr_send_ready(u8 msr){
    return (msr & (FDC2_MSR_RQM | FDC2_MSR_DIO)) ==
           FDC2_MSR_RQM;
}
static inline bool fdc2_msr_recv_ready(u8 msr){
    return (msr & (FDC2_MSR_RQM | FDC2_MSR_DIO)) ==
           (FDC2_MSR_RQM | FDC2_MSR_DIO);
}
static inline bool fdc2_version_ok(u8 v){
    return v == FDC2_VERSION_82077;
}
static inline bool fdc2_present(u8 msr){
    return msr != 0xFFu &&
           (msr & FDC2_MSR_RQM) != 0;
}
bool fdc2_init(void);
#endif
