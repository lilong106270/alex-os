#ifndef LONGOS_ISA_SERIAL3_H
#define LONGOS_ISA_SERIAL3_H
#include "types.h"

/* s158 ISA serial COM3 (16550 UART at 0x3E8, IRQ4).
   serial.c drives COM1 0x3F8 as the console and
   isa_serial2.c (s156) claims COM2 0x2F8; the
   third UART was uncovered. Claim face: scratch
   register (+7) write/readback plus LSR THRE.
   Absent port floats 0xFF. No interrupt or data
   path is wired yet (IRQ4 is shared with COM1). */
#define ISA_SERIAL3_BASE 0x3E8u
#define ISA_SERIAL3_SCRATCH (ISA_SERIAL3_BASE + 7u)
#define ISA_SERIAL3_LSR (ISA_SERIAL3_BASE + 5u)
#define ISA_SERIAL3_LSR_THRE 0x20u

static inline bool isa_serial3_scratch_ok(u8 a, u8 b){
    return a == 0xA5u && b == 0x5Au;
}
static inline bool isa_serial3_lsr_ok(u8 lsr){
    return (lsr & ISA_SERIAL3_LSR_THRE) != 0 &&
           lsr != 0xFFu;
}
static inline bool isa_serial3_present(u8 scratch_after_a5){
    return scratch_after_a5 != 0xFFu;
}
bool isa_serial3_init(void);
#endif
