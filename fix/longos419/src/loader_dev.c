/* loader_dev.c - s155 QEMU loader magic claim.
   Silent when the magic pair is absent. */
#include "loader_dev.h"
#ifndef LOADER_DEV_HOST_TEST
#include "serial.h"

bool loader_dev_init(void){
    volatile u32 *p = (volatile u32 *)(u64)LOADER_DEV_ADDR;
    u32 magic = p[0], tag = p[1];
    if(!loader_dev_magic_ok(magic, tag))
        return false;   /* absent: silent */
    serial_text("[LOADER] addr=");
    serial_hex32(LOADER_DEV_ADDR);
    serial_text(" magic=");
    serial_hex32(magic);
    serial_text(" tag=");
    serial_hex32(tag);
    serial_text(" PASS (unverified on real hw)\r\n");
    return true;
}
#endif
