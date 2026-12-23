#ifndef LONGOS_FDC_H
#define LONGOS_FDC_H
#include "types.h"

/* s138 ISA floppy controller (82077AA, IO 0x3F0, IRQ6,
   DMA2): DOR 0x3F2, MSR 0x3F4, FIFO 0x3F5, DIR/CCR 0x3F7.
   MSR: RQM 0x80 (ready), DIO 0x40 (1 = FDC->CPU),
   NDMA 0x20, CB 0x10 (busy), drive busy 0x0F.
   Commands: VERSION 0x10 (->0x90), SPECIFY 0x03,
   RECALIBRATE 0x07, SENSE INTERRUPT 0x08, SEEK 0x0F,
   READ DATA 0xE6 (MT|MFM|SK), WRITE DATA 0xC5 (MT|MFM).
   Clean implementation from the 82077 register/command
   layout. */
#define FDC_DOR   0x3F2u
#define FDC_MSR   0x3F4u
#define FDC_FIFO  0x3F5u
#define FDC_CCR   0x3F7u
#define FDC_MSR_RQM 0x80u
#define FDC_MSR_DIO 0x40u
#define FDC_MSR_CB  0x10u
#define FDC_CMD_VERSION 0x10u
#define FDC_CMD_SPECIFY 0x03u
#define FDC_CMD_RECAL   0x07u
#define FDC_CMD_SENSEI  0x08u
#define FDC_CMD_SEEK    0x0Fu
#define FDC_CMD_READ    0xE6u
#define FDC_VERSION_82077 0x90u
/* DOR: motor0 0x10, DMA/IRQ enable 0x08, reset release
   0x04, drive select bits0-1. */
#define FDC_DOR_MOTOR0 0x10u
#define FDC_DOR_ENABLE 0x08u
#define FDC_DOR_NRESET 0x04u
/* ISA DMA channel 2 registers. */
#define FDC_DMA_MASK   0x0Au
#define FDC_DMA_MODE   0x0Bu
#define FDC_DMA_CLEAR  0x0Cu
#define FDC_DMA_ADDR   0x04u
#define FDC_DMA_COUNT  0x05u
#define FDC_DMA_PAGE   0x81u
#define FDC_DMA_MODE_READ  0x46u /* single, increment, read */
#define FDC_DMA_MODE_WRITE 0x4Au
static inline bool fdc_version_ok(u8 v){
    return v == FDC_VERSION_82077;
}
static inline bool fdc_msr_send_ready(u8 msr){
    return (msr & (FDC_MSR_RQM | FDC_MSR_DIO)) == FDC_MSR_RQM;
}
static inline bool fdc_msr_recv_ready(u8 msr){
    return (msr & (FDC_MSR_RQM | FDC_MSR_DIO)) ==
           (FDC_MSR_RQM | FDC_MSR_DIO);
}
/* ST0: interrupt code bits7-6, seek end bit5, head bit2,
   drive bits1-0. Normal termination = IC 00. */
static inline bool fdc_st0_seek_end(u8 st0){
    return (st0 & 0x20u) != 0 && (st0 & 0xC0u) == 0;
}
static inline bool fdc_st0_ok(u8 st0){
    return (st0 & 0xC0u) == 0;
}
/* 1.44M geometry: 80 cyl, 2 heads, 18 sectors/track. */
static inline bool fdc_chs_ok(u32 cyl, u32 head, u32 sec){
    return cyl < 80 && head < 2 && sec >= 1 && sec <= 18;
}
static inline u32 fdc_lba(u32 cyl, u32 head, u32 sec){
    return ((cyl * 2 + head) * 18) + (sec - 1);
}
/* ISA DMA suitability: below 16MiB, no 64KiB crossing. */
static inline bool fdc_dma_ok(u32 addr, u32 len){
    if(len == 0 || addr + len > 0x1000000u) return false;
    return (addr & 0xFFFFu) + len <= 0x10000u;
}
static inline u8 fdc_dma_page(u32 addr){
    return (u8)(addr >> 16);
}
static inline u16 fdc_dma_offset(u32 addr){
    return (u16)(addr & 0xFFFFu);
}
bool fdc_init(void);
#endif
