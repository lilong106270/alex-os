#ifndef LONGOS_GUS_H
#define LONGOS_GUS_H
#include "types.h"

/* s136 Gravis Ultrasound GF1 (ISA, default base 0x240).
   Global registers are indirect: select via base+0x103,
   data low base+0x104, data high base+0x105; DRAM data
   port base+0x107. Register 0x4C is reset (bit0 run,
   bit1 DAC enable, bit2 IRQ enable); 0x0E active voices;
   0x43/0x44 DRAM address low/high. Detection is a DRAM
   poke/peek pattern: an absent card reads 0xFF and stays
   silent. Clean implementation from the GF1 layout. */
#define GUS_BASE        0x240u
#define GUS_REG_SELECT  (GUS_BASE + 0x103u)
#define GUS_DATA_LOW    (GUS_BASE + 0x104u)
#define GUS_DATA_HIGH   (GUS_BASE + 0x105u)
#define GUS_DRAM_DATA   (GUS_BASE + 0x107u)
#define GUS_R_ACTIVE_VOICES 0x0Eu
#define GUS_R_DRAM_ADDR_LO  0x43u
#define GUS_R_DRAM_ADDR_HI  0x44u
#define GUS_R_RESET         0x4Cu
#define GUS_RESET_RUN   0x01u
#define GUS_RESET_DAC   0x02u
static inline u16 gus_dram_addr_lo(u32 addr){
    return (u16)(addr & 0xFFFFu);
}
static inline u8 gus_dram_addr_hi(u32 addr){
    return (u8)((addr >> 16) & 0xFFu);
}
static inline bool gus_pattern_ok(u8 a, u8 b, u8 c, u8 d){
    return a == 0xA5 && b == 0x5A && c == 0x3C && d == 0xC3;
}
bool gus_init(void);
#endif
