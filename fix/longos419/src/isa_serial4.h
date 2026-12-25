#ifndef LONGOS_ISA_SERIAL4_H
#define LONGOS_ISA_SERIAL4_H
#include "types.h"

/* s159 ISA serial COM4 (16550 UART at 0x2E8, IRQ3).
   serial.c drives COM1 0x3F8 as the console,
   isa_serial2.c (s156) claims COM2 0x2F8 and
   isa_serial3.c (s158) claims COM3 0x3E8; the
   fourth UART was uncovered. Claim face: scratch
   register (+7) write/readback plus LSR THRE.
   Absent port floats 0xFF. No interrupt or data
   path is wired yet (IRQ3 is shared with COM2). */
#define ISA_SERIAL4_BASE 0x2E8u
#define ISA_SERIAL4_SCRATCH (ISA_SERIAL4_BASE + 7u)
#define ISA_SERIAL4_LSR (ISA_SERIAL4_BASE + 5u)
#define ISA_SERIAL4_LSR_THRE 0x20u

static inline bool isa_serial4_scratch_ok(u8 a, u8 b){
    return a == 0xA5u && b == 0x5Au;
}
static inline bool isa_serial4_lsr_ok(u8 lsr){
    return (lsr & ISA_SERIAL4_LSR_THRE) != 0 &&
           lsr != 0xFFu;
}
static inline bool isa_serial4_present(u8 scratch_after_a5){
    return scratch_after_a5 != 0xFFu;
}
bool isa_serial4_init(void);
#endif
