#ifndef LONGOS_DEBUGCON_H
#define LONGOS_DEBUGCON_H
#include "types.h"

/* s149 isa-debugcon: Bochs/QEMU debug port 0xE9.
   Write-only byte sink to a host chardev; QEMU
   returns the configured readback byte on read,
   which is the presence gate (rig injects 0xA5;
   absent port floats 0xFF and stays silent). */
#define DEBUGCON_PORT     0xE9u
#define DEBUGCON_READBACK 0xA5u

static inline bool debugcon_present(u8 v){
    return v == DEBUGCON_READBACK;
}
bool debugcon_init(void);
#endif
