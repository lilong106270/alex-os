#ifndef LONGOS_DEBUG_EXIT_H
#define LONGOS_DEBUG_EXIT_H
#include "types.h"

/* s150 isa-debug-exit: Bochs/QEMU debug exit
   port 0x501. Write-only, no presence readback:
   a byte write exits QEMU with (value<<1)|1.
   fw_cfg gated like s147 ib700 -- without the
   rig gate file it stays silent and never
   writes, so production boots cannot exit. */
#define DEBUG_EXIT_PORT 0x501u
#define DEBUG_EXIT_CODE 0x33u

static inline u32 debug_exit_qemu_rc(u8 v){
    return ((u32)v << 1) | 1u;
}
bool debug_exit_init(void);
#endif
