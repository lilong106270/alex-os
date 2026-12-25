#ifndef LONGOS_PORT92_H
#define LONGOS_PORT92_H
#include "types.h"

/* s163 port 0x92 A20 gate claim: bit1 = A20 gate
   enabled, bit0 = fast reset (must read 0).
   Chipset-resident face (q35/i440fx). Read only:
   never writes A20 or the reset bit. Floating
   0xFF (absent) stays silent. Clean implementation
   from the port 92 layout. */
#define PORT92_PORT 0x92u
static inline bool port92_present(u8 v){
    return v != 0xFFu;
}
static inline bool port92_a20_on(u8 v){
    return (v & 0x02u) != 0;
}
static inline bool port92_reset_clear(u8 v){
    return (v & 0x01u) == 0;
}
static inline bool port92_face_ok(u8 v){
    return port92_present(v) && port92_a20_on(v) &&
           port92_reset_clear(v);
}
bool port92_init(void);
#endif
