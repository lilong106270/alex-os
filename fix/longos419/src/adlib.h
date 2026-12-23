#ifndef LONGOS_ADLIB_H
#define LONGOS_ADLIB_H
#include "types.h"

/* s133 Yamaha YM3812 OPL2 (AdLib, ISA 0x388 addr/status,
   0x389 data). Timer detection: reg 0x04=0x60 then 0x80
   clears IRQ/timer flags (status bits 7:5 read 0), timer1
   reg 0x02=0xFF, reg 0x04=0x21 starts timer1; after >80us
   status IRQ (0x80) and timer1 (0x40) bits are set. Absent
   hardware floats the status port at 0xFF. Channel 0
   operators at 0x20/0x23, levels 0x40/0x43, AD 0x60/0x63,
   SR 0x80/0x83, fnum low 0xA0, key-on/block/fnum-high 0xB0,
   feedback/connection 0xC0. fnum = freq * 2^(20-block) /
   49716. Clean implementation from the YM3812 layout. */
#define ADLIB_PORT_ADDR 0x388u
#define ADLIB_PORT_DATA 0x389u
#define ADLIB_STATUS_IRQ    0x80u
#define ADLIB_STATUS_TIMER1 0x40u
#define ADLIB_STATUS_TIMER2 0x20u

static inline bool adlib_status_clear(u8 st){
    return (st & 0xE0u) == 0;
}
static inline bool adlib_timer_fired(u8 st){
    return (st & (ADLIB_STATUS_IRQ | ADLIB_STATUS_TIMER1)) ==
           (ADLIB_STATUS_IRQ | ADLIB_STATUS_TIMER1);
}
/* 440 Hz at block 4: fnum 580 (0x244). */
static inline u32 adlib_fnum(u32 freq, u32 block){
    return (freq << (20u - block)) / 49716u;
}
static inline u8 adlib_keyon_reg(u32 block, u32 fnum){
    return (u8)(0x20u | ((block & 7u) << 2) |
                ((fnum >> 8) & 3u));
}
bool adlib_init(void);
#endif
