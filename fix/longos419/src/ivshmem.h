#ifndef LONGOS_IVSHMEM_H
#define LONGOS_IVSHMEM_H
#include "types.h"

/* s130 ivshmem-plain (PCI 1af4:1110): BAR0 registers (unused in
   plain mode), BAR2 is the shared memory region (64-bit
   prefetchable). Clean implementation from the ivshmem layout. */
#define IVSHMEM_MAGIC_LEN 12u

static inline bool ivshmem_id_match(u16 vendor, u16 device){
    return vendor == 0x1af4 && device == 0x1110;
}
/* BAR2 must be a nonzero memory BAR to claim. */
static inline bool ivshmem_bar_ok(u64 bar2, u8 bar2_is_io){
    return bar2 != 0 && !bar2_is_io;
}
static inline const char *ivshmem_magic(void){ return "ALEXS130SHM!"; }
static inline bool ivshmem_magic_ok(const volatile u8 *p){
    const char *m = ivshmem_magic();
    for(u32 i = 0; i < IVSHMEM_MAGIC_LEN; i++)
        if(p[i] != (u8)m[i]) return false;
    return true;
}
bool ivshmem_init(void);
#endif
