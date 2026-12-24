#ifndef LONGOS_LOADER_DEV_H
#define LONGOS_LOADER_DEV_H
#include "types.h"

/* s155 QEMU loader device: host writes a magic
   dword pair into guest RAM before boot
   (-device loader,addr=...,data=...,data-len=4).
   Address sits near the top of the first GiB so
   the early allocator (low-up) does not reuse it
   before the init chain, and every gate boot
   (>=1GiB) maps it; absent loader reads zeros
   and stays silent. Claim only. */
#define LOADER_DEV_ADDR 0x3F000000u
#define LOADER_DEV_MAGIC 0xA155C0DEu
#define LOADER_DEV_TAG 0x1550u

static inline bool loader_dev_magic_ok(u32 magic, u32 tag){
    return magic == LOADER_DEV_MAGIC && tag == LOADER_DEV_TAG;
}
bool loader_dev_init(void);
#endif
