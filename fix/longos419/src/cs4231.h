#ifndef LONGOS_CS4231_H
#define LONGOS_CS4231_H
#include "types.h"

/* s135 Crystal CS4231A WSS codec (ISA, default base 0x530).
   Ports: +0 index address (bit6 MCE, bit5 TRD, bits4:0
   register), +1 indexed data, +2 status, +3 PIO data.
   Indirect regs: I6/I7 left/right DAC volume (bit7 mute,
   bits5:0 attenuation), I8 playback format (bits7:4 sample
   rate select, bits3:1 format, bit0 stereo), I9 interface
   config (bit0 PEN playback enable), I25 version/ID.
   I8 rate select 0 = 8000 Hz; format 0 = 8-bit unsigned.
   ISA DMA channel 1 single-cycle playback like sb16.
   Clean implementation from the CS4231 register layout. */
#define CS4231_BASE 0x530u
#define CS4231_PORT_INDEX 0u
#define CS4231_PORT_DATA  1u
#define CS4231_PORT_STATUS 2u
#define CS4231_IDX_MCE 0x40u
#define CS4231_REG_DAC_L 6u
#define CS4231_REG_DAC_R 7u
#define CS4231_REG_FORMAT 8u
#define CS4231_REG_IFACE 9u
#define CS4231_REG_VERSION 25u
#define CS4231_IFACE_PEN 0x01u

/* I8: rate_sel in bits7:4, fmt in bits3:1, stereo bit0. */
static inline u8 cs4231_format_reg(u8 rate_sel, u8 fmt,
                                   bool stereo){
    return (u8)((rate_sel << 4) | (fmt << 1) |
                (stereo ? 1u : 0u));
}
/* DAC volume: mute bit7, attenuation bits5:0 (0 = loudest). */
static inline u8 cs4231_volume_reg(bool mute, u8 atten){
    return (u8)((mute ? 0x80u : 0u) | (atten & 0x3Fu));
}
static inline bool cs4231_volume_ok(u8 got, u8 want){
    return (got & 0xBFu) == (want & 0xBFu);
}
/* Absent ISA hardware floats the index port at 0xFF, and
   unrelated decodes can read 0x00 (rig boot2 false hit at
   0x604); a present codec answers a stable version that is
   neither (QEMU cs4231a reads 0x08). */
static inline bool cs4231_present(u8 version){
    return version != 0xFFu && version != 0x00u;
}
bool cs4231_init(void);
#endif
