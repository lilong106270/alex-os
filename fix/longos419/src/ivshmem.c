/* ivshmem.c - s130 ivshmem-plain shared memory.
   Claims the device, writes a magic at the head and tail of
   the BAR2 shared region and reads it back; the rig checks
   the host-side backing file. No device is silent; a present
   device is loud, never fatal. */
#include "ivshmem.h"
#ifndef IVSHMEM_HOST_TEST
#include "pci.h"
#include "serial.h"

bool ivshmem_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !ivshmem_id_match(dv->vendor, dv->device)) continue;
        if(!ivshmem_bar_ok(dv->bars[2], dv->bar_is_io[2])){
            serial_text("[IVSHMEM] FAIL bar2=");
            serial_hex64(dv->bars[2]);
            serial_text("\r\n");
            return false;
        }
        u16 cmd = pci_read16(dv->bus, dv->dev, dv->func, 0x04);
        pci_write16(dv->bus, dv->dev, dv->func, 0x04, (u16)(cmd | 0x7));
        volatile u8 *shm = (volatile u8 *)(uptr)dv->bars[2];
        const char *m = ivshmem_magic();
        for(u32 k = 0; k < IVSHMEM_MAGIC_LEN; k++){
            shm[k] = (u8)m[k];
            shm[4096 + k] = (u8)m[k];
        }
        __asm__ volatile("mfence" ::: "memory");
        if(ivshmem_magic_ok(shm) && ivshmem_magic_ok(shm + 4096)){
            serial_text("[IVSHMEM] PASS bar2=");
            serial_hex64(dv->bars[2]);
            serial_text(" (unverified on real hw)\r\n");
            return true;
        }
        serial_text("[IVSHMEM] FAIL readback\r\n");
        return false;
    }
    return false;
}
#endif
