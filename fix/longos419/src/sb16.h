#ifndef LONGOS_SB16_H
#define LONGOS_SB16_H
#include "types.h"

/* s132 Creative Sound Blaster 16 (ISA, DSP at base+0x0..0xF,
   default base 0x220, IRQ5, DMA1/5). DSP: reset +6 (write 1,
   wait, write 0, then read +0xA == 0xAA), read data +0xA,
   write cmd/data +0xC (bit7 busy), read status +0xE (bit7
   data available / IRQ ack for 8-bit DMA), mixer addr +4,
   mixer data +5. Commands: speaker on 0xD1, version 0xE1
   (major, minor), time constant 0x40, 8-bit DMA single-cycle
   output 0x14 (len-1 lo, hi), halt DMA 0xD0, exit auto-init
   0xDA. Time constant = 256 - 1000000/rate.
   ISA DMA (8237) channel 1: mask 0x0A, mode 0x0B, clear
   flip-flop 0x0C, address 0x02, count 0x03, page 0x83.
   Mode byte: single transfer, increment, read (mem->dev),
   channel 1 = 0x49. Buffer must be below 16MiB and must not
   cross a 64KiB boundary.
   Clean implementation from the SB16 DSP interface layout. */
#define SB16_DSP_RESET 0x6u
#define SB16_DSP_READ 0xAu
#define SB16_DSP_WRITE 0xCu
#define SB16_DSP_RSTATUS 0xEu
#define SB16_CMD_SPEAKER_ON 0xD1u
#define SB16_CMD_VERSION 0xE1u
#define SB16_CMD_TIME_CONST 0x40u
#define SB16_CMD_DMA8_OUT 0x14u
#define SB16_CMD_HALT_DMA 0xD0u
#define SB16_DMA1_MASK 0x0Au
#define SB16_DMA1_MODE 0x0Bu
#define SB16_DMA1_CLEAR_FF 0x0Cu
#define SB16_DMA1_ADDR 0x02u
#define SB16_DMA1_COUNT 0x03u
#define SB16_DMA1_PAGE 0x83u
#define SB16_DMA1_MODE_SINGLE_READ 0x49u

static inline u8 sb16_time_const(u32 rate){
    if(rate == 0) return 0;
    return (u8)(256u - 1000000u / rate);
}
static inline u32 sb16_const_rate(u8 tc){
    return 1000000u / (256u - tc);
}
static inline bool sb16_version_ok(u8 major){
    return major >= 4;
}
/* ISA DMA suitability: below 16MiB, no 64KiB crossing. */
static inline bool sb16_dma_ok(u32 addr, u32 len){
    if(len == 0 || addr + len > 0x1000000u) return false;
    return (addr & 0xFFFFu) + len <= 0x10000u;
}
static inline u8 sb16_dma_page(u32 addr){
    return (u8)(addr >> 16);
}
static inline u16 sb16_dma_offset(u32 addr){
    return (u16)(addr & 0xFFFFu);
}
bool sb16_init(void);
#endif
