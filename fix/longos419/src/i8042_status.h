#ifndef LONGOS_I8042_STATUS_H
#define LONGOS_I8042_STATUS_H
#include "types.h"

/* s163 i8042 PS/2 controller status claim: status
   port 0x64 bit2 = system flag (set after POST).
   Chipset-resident face (q35/i440fx). Read only:
   status reads do not consume the data port, so
   the keyboard/mouse data path is untouched.
   Floating 0xFF (absent) stays silent. Clean
   implementation from the i8042 status layout. */
#define I8042_STATUS_PORT 0x64u
static inline bool i8042_present(u8 st){
    return st != 0xFFu;
}
static inline bool i8042_sysflag(u8 st){
    return (st & 0x04u) != 0;
}
static inline bool i8042_face_ok(u8 st){
    return i8042_present(st) && i8042_sysflag(st);
}
bool i8042_status_init(void);
#endif
