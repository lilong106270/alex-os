/* virtio_mem.c - s135 virtio-mem hotplug memory, polled.
   Modern transport, no queue. Selftest at init: read the
   config, plug the full requested size, verify the plugged
   readback, write a magic at the region head and read it
   back; the rig checks the host-side backend file. No
   device is silent; a present device is loud, never fatal. */
#include "virtio_mem.h"
#ifndef VMEM_HOST_TEST
#include "virtio.h"
#include "pci.h"
#include "serial.h"

static virtio_modern_t vm_mod;

bool virtio_mem_init(void){
    for(u32 i = 0; i < pci_count(); i++){
        const pci_device_t *dv = pci_device(i);
        if(!dv || !vmem_id_match(dv->vendor, dv->device))
            continue;
        if(!virtio_modern_caps(dv, &vm_mod)){
            serial_text("[VIRTIO-MEM] FAIL caps\r\n");
            return false;
        }
        virtio_modern_begin(&vm_mod);
        u64 feats = virtio_modern_host_features(&vm_mod);
        virtio_modern_guest_features(&vm_mod,
            feats & ((1ull << 32) | 3ull));
        serial_text("[VIRTIO-MEM] feats=");
        serial_hex64(feats);
        serial_text("\r\n");
        if(!virtio_modern_features_ok(&vm_mod)){
            serial_text("[VIRTIO-MEM] FAIL features_ok\r\n");
            return false;
        }
        virtio_modern_driver_ok(&vm_mod);
        u64 block = 0, requested = 0, usable = 0, plugged = 0;
        virtio_modern_config_read(&vm_mod, VMEM_CFG_BLOCK_SIZE,
                                  &block, 8);
        virtio_modern_config_read(&vm_mod, VMEM_CFG_REQUESTED,
                                  &requested, 8);
        virtio_modern_config_read(&vm_mod, VMEM_CFG_USABLE,
                                  &usable, 8);
        virtio_modern_config_read(&vm_mod, VMEM_CFG_PLUGGED,
                                  &plugged, 8);
        uptr region = 0;
        for(u32 b = 0; b < 6; b++){
            if(dv->bar_is_io[b] || !dv->bars[b]) continue;
            uptr base = (uptr)(dv->bars[b] & ~0xFull);
            if(b == 2 && base) region = base;
        }
        if(!region){
            u64 raddr = 0;
            virtio_modern_config_read(&vm_mod, 16, &raddr, 8);
            region = (uptr)raddr;
        }
        serial_text("[VIRTIO-MEM] claim block=");
        serial_hex64(block);
        serial_text(" requested=");
        serial_hex64(requested);
        serial_text(" usable=");
        serial_hex64(usable);
        serial_text(" plugged=");
        serial_hex64(plugged);
        serial_text(" region=");
        serial_hex64(region);
        serial_text("\r\n");
        if(!vmem_cfg_ok(block, requested, usable) || !region){
            serial_text("[VIRTIO-MEM] FAIL cfg\r\n");
            return false;
        }
        /* Single 64-bit MMIO write of plugged_size. */
        *(volatile u64 *)(vm_mod.device_cfg + VMEM_CFG_PLUGGED) =
            requested;
        __asm__ volatile("mfence" ::: "memory");
        u64 plugged2 = 0;
        virtio_modern_config_read(&vm_mod, VMEM_CFG_PLUGGED,
                                  &plugged2, 8);
        volatile u8 *mem = (volatile u8 *)region;
        const char *m = vmem_magic();
        for(u32 k = 0; k < VMEM_MAGIC_LEN; k++) mem[k] = (u8)m[k];
        __asm__ volatile("mfence" ::: "memory");
        serial_text("[VIRTIO-MEM] plugged2=");
        serial_hex64(plugged2);
        serial_text("\r\n");
        if(plugged2 != requested || !vmem_magic_ok(mem)){
            serial_text("[VIRTIO-MEM] FAIL plug/readback\r\n");
            return false;
        }
        serial_text("[VIRTIO-MEM] PASS plug+magic"
                    " (unverified on real hw)\r\n");
        return true;
    }
    return false;
}
#endif
