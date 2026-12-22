#ifndef LONGOS_ES1370_H
#define LONGOS_ES1370_H
#include "types.h"

/* s131 Ensoniq AudioPCI ES1370 (PCI 1274:5000), I/O BAR0.
   CONTROL 0x00 (PCLKDIV bits28:16, DAC2_EN bit5, CDC_EN bit1),
   STATUS 0x04 (DAC2 intr bit1, codec busy bits10:8),
   MEM_PAGE 0x0c (0x0c = DAC frame info page), CODEC 0x10
   (AK4531 write: reg<<8 | val), SERIAL_CONTROL 0x20
   (DAC2 16bit bit3, stereo bit2), DAC2_SCOUNT 0x28,
   page-0x0c window: DAC2_FRAMEADR 0x38, DAC2_FRAMECNT 0x3c
   (buffer size in dwords - 1). DAC2 rate = 1411200/(div+2).
   Clean implementation from the ES1370 register layout. */
#define ES1370_REG_CONTROL 0x00u
#define ES1370_REG_STATUS 0x04u
#define ES1370_REG_MEMPAGE 0x0cu
#define ES1370_REG_CODEC 0x10u
#define ES1370_REG_SERIAL 0x20u
#define ES1370_REG_DAC2_SCOUNT 0x28u
#define ES1370_REG_DAC2_FRAMEADR 0x38u
#define ES1370_REG_DAC2_FRAMECNT 0x3cu
#define ES1370_CTRL_DAC2_EN 0x20u
#define ES1370_CTRL_CDC_EN 0x02u
#define ES1370_STAT_DAC2 0x02u
#define ES1370_STAT_CSTAT 0x400u
#define ES1370_SCTRL_P2_16BIT_STEREO 0x0cu

static inline bool es1370_id_match(u16 vendor, u16 device){
    return vendor == 0x1274 && device == 0x5000;
}
/* PCLKDIV for a DAC2 sample rate: div = 1411200/rate - 2. */
static inline u32 es1370_rate_div(u32 rate){
    if(rate == 0) return 0;
    return 1411200u / rate - 2u;
}
static inline u32 es1370_div_rate(u32 div){
    return 1411200u / (div + 2u);
}
/* Frame-count register value: buffer dwords - 1. */
static inline u32 es1370_framecnt(u32 buf_bytes){
    return buf_bytes / 4u - 1u;
}
static inline u32 es1370_control(u32 rate){
    return (es1370_rate_div(rate) << 16) |
           ES1370_CTRL_DAC2_EN | ES1370_CTRL_CDC_EN;
}
bool es1370_init(void);
#endif
