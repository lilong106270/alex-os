#ifndef LONGOS_PORT61_H
#define LONGOS_PORT61_H
#include "types.h"

/* s165 port 0x61 claim: NMI status / speaker
   control read face. Bit4 is the refresh
   toggle (~15 us), bit5 PIT ch2 output,
   bits1-0 speaker gate/data. Chipset-resident
   face (q35/i440fx); apic_timer uses only the
   ch2 gate face, so this claim is read-only:
   status reads, never writes speaker/NMI bits.
   Floating 0xFF stays silent.
   Clean implementation from the 0x61 layout. */
#define PORT61_IO 0x61u
static inline bool port61_present(u8 v){
    return v != 0xFFu;
}
static inline bool port61_refresh(u8 v){
    return (v & 0x10u) != 0;
}
static inline bool port61_toggled(u8 a, u8 b){
    return port61_refresh(a) != port61_refresh(b);
}
static inline bool port61_face_ok(u8 first, bool toggled){
    return port61_present(first) && toggled;
}
bool port61_init(void);
#endif
