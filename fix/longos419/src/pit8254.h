#ifndef LONGOS_PIT8254_H
#define LONGOS_PIT8254_H
#include "types.h"

/* s164 PIT 8254 claim: channel 0 readback
   (command 0xC2 latches status + count; status
   bit0 = BCD, bits5-4 = RW mode, bits3-1 = mode).
   Chipset-resident face (q35/i440fx); the kernel
   ticks on HPET, so the PIT face is read-only
   here: latch/readback only, never writes count
   or mode. Floating 0xFF status stays silent.
   Clean implementation from the 8254 layout. */
#define PIT8254_CH0 0x40u
#define PIT8254_CMD 0x43u
static inline bool pit8254_present(u8 st){
    return st != 0xFFu;
}
static inline bool pit8254_binary(u8 st){
    return (st & 0x01u) == 0;
}
static inline bool pit8254_mode_ok(u8 st){
    /* mode bits3-1: 0-5 valid (6/7 alias 2/3);
       RW bits5-4 read 00 in the QEMU model
       (rig-diag1 status=86), so RW is printed
       via status but not gated on. */
    return ((st >> 1) & 0x07u) <= 5u;
}
static inline bool pit8254_running(u16 a, u16 b){
    return a != b;
}
static inline bool pit8254_face_ok(u8 st, u16 a, u16 b){
    return pit8254_present(st) &&
           pit8254_binary(st) && pit8254_mode_ok(st) &&
           pit8254_running(a, b);
}
bool pit8254_init(void);
#endif
